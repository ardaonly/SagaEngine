// SPDX-License-Identifier: MPL-2.0
/// @file AuthoritativeMovementCoreTests.cpp
/// @brief Unit tests for the server-owned authoritative movement core.

#include "SagaEngine/ServerAuthority/Simulation/AuthoritativeMovementCore.h"
#include "SagaEngine/ServerAuthority/Simulation/MovementPrediction.h"

#include <gtest/gtest.h>

#include <cmath>
#include <limits>

namespace
{

using SagaEngine::ServerAuthority::Simulation::AuthoritativeMovementCore;
using SagaEngine::ServerAuthority::Simulation::AuthoritativeMovementCoreConfig;
using SagaEngine::ServerAuthority::Simulation::AuthoritativeMovementDecision;
using SagaEngine::ServerAuthority::Simulation::ClientId;
using SagaEngine::ServerAuthority::Simulation::EntityId;
using SagaEngine::ServerAuthority::Simulation::InputCommand;
using SagaEngine::ServerAuthority::Simulation::MovementDecision;
using SagaEngine::ServerAuthority::Simulation::MovementResponse;
using SagaEngine::ServerAuthority::Simulation::MovementValidator;
using SagaEngine::ServerAuthority::Simulation::Vector3;

constexpr ClientId kClient = 7;
constexpr EntityId kEntity = 42;

InputCommand MoveCommand(std::uint64_t sequence,
                         float         x = 1.0f,
                         float         y = 0.0f,
                         float         z = 0.0f)
{
    InputCommand command;
    command.sequence = sequence;
    command.clientTick = 1;
    command.serverRecvTick = 1;
    command.moveX = x;
    command.moveY = y;
    command.moveZ = z;
    return command;
}

AuthoritativeMovementCoreConfig DefaultConfig()
{
    AuthoritativeMovementCoreConfig config;
    config.movementUnitsPerSecond = 6.0f;
    config.maxInputMagnitude = 1.0f;
    config.maxCommandsPerClientPerTick = 8;
    config.movementValidator.maxHorizontalSpeed = 12.0f;
    config.movementValidator.maxVerticalSpeed = 12.0f;
    config.movementValidator.maxAcceleration = 40.0f;
    config.movementValidator.teleportDistance = 20.0f;
    return config;
}

void ExpectPosition(const Vector3& position, float x, float y, float z)
{
    EXPECT_FLOAT_EQ(position.x, x);
    EXPECT_FLOAT_EQ(position.y, y);
    EXPECT_FLOAT_EQ(position.z, z);
}

} // anonymous namespace

TEST(AuthoritativeMovementCoreTests, OwnedInputMutatesOnlyDuringTick)
{
    AuthoritativeMovementCore core(DefaultConfig());
    ASSERT_TRUE(core.RegisterActor(kClient, kEntity, Vector3{0.0f, 0.0f, 0.0f}));

    const auto enqueue = core.EnqueueInput(kClient, kEntity, MoveCommand(1));
    EXPECT_EQ(enqueue.decision, AuthoritativeMovementDecision::Queued);
    EXPECT_FALSE(enqueue.mutated);
    EXPECT_FALSE(enqueue.dirty);

    auto beforeTick = core.GetActorPosition(kEntity);
    ASSERT_TRUE(beforeTick.has_value());
    ExpectPosition(*beforeTick, 0.0f, 0.0f, 0.0f);

    const auto report = core.Tick(1, 1.0f);
    ASSERT_EQ(report.results.size(), 1u);
    EXPECT_EQ(report.results[0].decision, AuthoritativeMovementDecision::Accepted);
    EXPECT_EQ(report.results[0].validatorDecision, MovementDecision::Accept);
    EXPECT_TRUE(report.results[0].mutated);
    EXPECT_TRUE(report.results[0].dirty);

    auto afterTick = core.GetActorPosition(kEntity);
    ASSERT_TRUE(afterTick.has_value());
    ExpectPosition(*afterTick, 6.0f, 0.0f, 0.0f);
}

TEST(AuthoritativeMovementCoreTests, UnknownClientInputIsRejected)
{
    AuthoritativeMovementCore core(DefaultConfig());

    const auto result = core.EnqueueInput(kClient, kEntity, MoveCommand(1));

    EXPECT_EQ(result.decision, AuthoritativeMovementDecision::RejectUnknownClient);
    EXPECT_FALSE(result.mutated);
    EXPECT_FALSE(result.dirty);
    EXPECT_TRUE(core.Tick(1, 1.0f).results.empty());
}

TEST(AuthoritativeMovementCoreTests, MismatchedOwnershipIsRejected)
{
    AuthoritativeMovementCore core(DefaultConfig());
    ASSERT_TRUE(core.RegisterActor(kClient, kEntity, Vector3{0.0f, 0.0f, 0.0f}));

    const auto result = core.EnqueueInput(kClient, static_cast<EntityId>(99), MoveCommand(1));

    EXPECT_EQ(result.decision, AuthoritativeMovementDecision::RejectOwnership);
    EXPECT_FALSE(result.mutated);
    EXPECT_TRUE(core.Tick(1, 1.0f).results.empty());

    auto position = core.GetActorPosition(kEntity);
    ASSERT_TRUE(position.has_value());
    ExpectPosition(*position, 0.0f, 0.0f, 0.0f);
}

TEST(AuthoritativeMovementCoreTests, OverMagnitudeAndNonFiniteInputAreRejected)
{
    AuthoritativeMovementCore core(DefaultConfig());
    ASSERT_TRUE(core.RegisterActor(kClient, kEntity, Vector3{0.0f, 0.0f, 0.0f}));

    EXPECT_EQ(core.EnqueueInput(kClient, kEntity, MoveCommand(1, 2.0f)).decision,
              AuthoritativeMovementDecision::RejectInput);

    auto nonFinite = MoveCommand(2);
    nonFinite.moveX = std::numeric_limits<float>::quiet_NaN();
    EXPECT_EQ(core.EnqueueInput(kClient, kEntity, nonFinite).decision,
              AuthoritativeMovementDecision::RejectInput);

    EXPECT_TRUE(core.Tick(1, 1.0f).results.empty());
}

TEST(AuthoritativeMovementCoreTests, ValidatorRejectionDoesNotMutateOrMarkDirty)
{
    auto config = DefaultConfig();
    config.movementUnitsPerSecond = 10.0f;
    config.movementValidator.teleportDistance = 1.0f;

    AuthoritativeMovementCore core(config);
    ASSERT_TRUE(core.RegisterActor(kClient, kEntity, Vector3{0.0f, 0.0f, 0.0f}));
    ASSERT_EQ(core.EnqueueInput(kClient, kEntity, MoveCommand(1)).decision,
              AuthoritativeMovementDecision::Queued);

    const auto report = core.Tick(1, 1.0f);
    ASSERT_EQ(report.results.size(), 1u);
    EXPECT_EQ(report.results[0].decision, AuthoritativeMovementDecision::RejectedByValidator);
    EXPECT_EQ(report.results[0].validatorDecision, MovementDecision::RejectTeleport);
    EXPECT_FALSE(report.results[0].mutated);
    EXPECT_FALSE(report.results[0].dirty);
    EXPECT_TRUE(report.dirtyEntityIds.empty());
    EXPECT_TRUE(core.ConsumeDirtyEntities().empty());

    auto position = core.GetActorPosition(kEntity);
    ASSERT_TRUE(position.has_value());
    ExpectPosition(*position, 0.0f, 0.0f, 0.0f);
}

TEST(AuthoritativeMovementCoreTests, AcceptedMovementMarksEntityDirty)
{
    AuthoritativeMovementCore core(DefaultConfig());
    ASSERT_TRUE(core.RegisterActor(kClient, kEntity, Vector3{0.0f, 0.0f, 0.0f}));
    ASSERT_EQ(core.EnqueueInput(kClient, kEntity, MoveCommand(1)).decision,
              AuthoritativeMovementDecision::Queued);

    const auto report = core.Tick(1, 1.0f);

    ASSERT_EQ(report.dirtyEntityIds.size(), 1u);
    EXPECT_EQ(report.dirtyEntityIds[0], kEntity);

    const auto dirty = core.ConsumeDirtyEntities();
    ASSERT_EQ(dirty.size(), 1u);
    EXPECT_EQ(dirty[0], kEntity);
    EXPECT_TRUE(core.ConsumeDirtyEntities().empty());
}

TEST(AuthoritativeMovementCoreTests, ClampedMovementMutatesAndMarksDirty)
{
    auto config = DefaultConfig();
    config.movementValidator.maxHorizontalSpeed = 1.0f;
    config.movementValidator.maxAcceleration = 100.0f;
    config.movementValidator.teleportDistance = 20.0f;
    config.movementValidator.toleranceBudget = 0.0f;

    AuthoritativeMovementCore core(config);
    ASSERT_TRUE(core.RegisterActor(kClient, kEntity, Vector3{0.0f, 0.0f, 0.0f}));
    ASSERT_EQ(core.EnqueueInput(kClient, kEntity, MoveCommand(1)).decision,
              AuthoritativeMovementDecision::Queued);

    const auto report = core.Tick(1, 1.0f);

    ASSERT_EQ(report.results.size(), 1u);
    EXPECT_EQ(report.results[0].decision, AuthoritativeMovementDecision::Clamped);
    EXPECT_EQ(report.results[0].validatorDecision, MovementDecision::Clamp);
    EXPECT_TRUE(report.results[0].mutated);
    EXPECT_TRUE(report.results[0].dirty);

    auto position = core.GetActorPosition(kEntity);
    ASSERT_TRUE(position.has_value());
    ExpectPosition(*position, 1.0f, 0.0f, 0.0f);
}

TEST(AuthoritativeMovementCoreTests, QueuedInputsDrainInSequenceOrder)
{
    AuthoritativeMovementCore core(DefaultConfig());
    ASSERT_TRUE(core.RegisterActor(kClient, kEntity, Vector3{0.0f, 0.0f, 0.0f}));

    ASSERT_EQ(core.EnqueueInput(kClient, kEntity, MoveCommand(3)).decision,
              AuthoritativeMovementDecision::Queued);
    ASSERT_EQ(core.EnqueueInput(kClient, kEntity, MoveCommand(1)).decision,
              AuthoritativeMovementDecision::Queued);
    ASSERT_EQ(core.EnqueueInput(kClient, kEntity, MoveCommand(2)).decision,
              AuthoritativeMovementDecision::Queued);

    const auto report = core.Tick(1, 1.0f);

    ASSERT_EQ(report.results.size(), 3u);
    EXPECT_EQ(report.results[0].inputSequence, 1u);
    EXPECT_EQ(report.results[1].inputSequence, 2u);
    EXPECT_EQ(report.results[2].inputSequence, 3u);

    auto position = core.GetActorPosition(kEntity);
    ASSERT_TRUE(position.has_value());
    ExpectPosition(*position, 6.0f, 0.0f, 0.0f);
}

TEST(AuthoritativeMovementCoreTests, DuplicateInputIsRejectedByQueue)
{
    AuthoritativeMovementCore core(DefaultConfig());
    ASSERT_TRUE(core.RegisterActor(kClient, kEntity, Vector3{0.0f, 0.0f, 0.0f}));

    EXPECT_EQ(core.EnqueueInput(kClient, kEntity, MoveCommand(1)).decision,
              AuthoritativeMovementDecision::Queued);
    EXPECT_EQ(core.EnqueueInput(kClient, kEntity, MoveCommand(1)).decision,
              AuthoritativeMovementDecision::RejectQueue);

    const auto report = core.Tick(1, 1.0f);

    ASSERT_EQ(report.results.size(), 1u);
    EXPECT_EQ(report.results[0].inputSequence, 1u);
}

TEST(AuthoritativeMovementCoreTests, BurstAndRepeatedTickShareOneTimeBudgetPerActor)
{
    for (std::size_t cap : {1u, 2u, 4u, 8u})
    {
        auto config = DefaultConfig();
        config.maxCommandsPerClientPerTick = cap;
        AuthoritativeMovementCore core(config);
        ASSERT_TRUE(core.RegisterActor(kClient, kEntity, {}));
        ASSERT_TRUE(core.RegisterActor(kClient + 1, kEntity + 1, {}));
        for (unsigned n = 1; n <= 4; ++n)
            ASSERT_EQ(core.EnqueueInput(kClient, kEntity, MoveCommand(n)).decision,
                      AuthoritativeMovementDecision::Queued);
        ASSERT_EQ(core.EnqueueInput(kClient + 1, kEntity + 1, MoveCommand(1)).decision,
                  AuthoritativeMovementDecision::Queued);
        const auto report = core.Tick(1, 1.f / 60);
        EXPECT_EQ(report.results.size(), (cap > 4 ? 4 : cap) + 1);
        EXPECT_NEAR(core.GetActorPosition(kEntity)->x, .1f, 1e-5f);
        EXPECT_NEAR(core.GetActorPosition(kEntity + 1)->x, .1f, 1e-5f);
        ASSERT_EQ(core.EnqueueInput(kClient, kEntity, MoveCommand(5)).decision,
                  AuthoritativeMovementDecision::Queued);
        EXPECT_TRUE(core.Tick(1, 1.f / 60).results.empty());
        EXPECT_TRUE(core.Tick(0, 1.f / 60).results.empty());
        EXPECT_NEAR(core.GetActorPosition(kEntity)->x, .1f, 1e-5f);
        EXPECT_FALSE(core.Tick(2, 1.f / 60).results.empty());
        EXPECT_NEAR(core.GetActorPosition(kEntity)->x, .2f, 1e-5f);
    }
}

TEST(AuthoritativeMovementCoreTests, DelayedDistinctTicksKeepTheirMovementAndOrder)
{
    AuthoritativeMovementCore core(DefaultConfig());
    ASSERT_TRUE(core.RegisterActor(kClient, kEntity, {}));
    for (unsigned n = 1; n <= 4; ++n)
    {
        auto command = MoveCommand(n);
        command.clientTick = n;
        command.serverRecvTick = 4;
        ASSERT_EQ(core.EnqueueInput(kClient, kEntity, command).decision,
                  AuthoritativeMovementDecision::Queued);
    }
    for (unsigned n = 1; n <= 4; ++n)
    {
        const auto report = core.Tick(n + 3, 1.f / 60);
        ASSERT_EQ(report.results.size(), 1u);
        EXPECT_EQ(report.results[0].inputSequence, n);
        EXPECT_NEAR(core.GetActorPosition(kEntity)->x, .1f * n, 1e-5f);
    }
}

TEST(AuthoritativeMovementCoreTests, EveryDigitalEdgeSurvivesWithoutToleranceAtDifferentTickRates)
{
    for (const float rate : {30.f, 60.f, 64.f, 120.f})
    {
        auto config = DefaultConfig();
        config.movementValidator.toleranceBudget = 0;
        AuthoritativeMovementCore core(config);
        ASSERT_TRUE(core.RegisterActor(kClient, kEntity, {}));
        for (unsigned n = 1; n <= 240; ++n)
        {
            const float direction = n % 2 == 0 ? 0.f : (n % 4 == 1 ? 1.f : -1.f);
            auto input = MoveCommand(n, direction);
            input.clientTick = input.serverRecvTick = n;
            input.buttonMask = n;
            input.requestAck = true;
            input.lookYaw = -0.25f;
            ASSERT_EQ(core.EnqueueInput(kClient, kEntity, input).decision, AuthoritativeMovementDecision::Queued);
            const auto report = core.Tick(n, 1.f / rate);
            ASSERT_EQ(report.results.size(), 1u);
            const auto& step = report.results.front();
            EXPECT_EQ(step.validatorDecision, MovementDecision::Accept);
            EXPECT_EQ(step.buttonMask, n);
            EXPECT_EQ(step.inputSequence, n);
            EXPECT_TRUE(step.requestAck);
            EXPECT_FLOAT_EQ(step.lookYaw, -0.25f);
            EXPECT_EQ(step.dirty, direction != 0);
            EXPECT_NEAR(step.finalPosition.x - step.previousPosition.x, direction * 6.f / rate, 1e-6f);
        }
        EXPECT_NEAR(core.GetActorPosition(kEntity)->x, 0.f, 1e-6f);
    }
}

TEST(AuthoritativeMovementCoreTests, ReportedPositionsStillEnforceAccelerationAndHardLimits)
{
    auto limits = DefaultConfig().movementValidator;
    limits.toleranceBudget = 0.f;
    MovementValidator validator(limits);
    validator.Track(kEntity, {});
    const auto burst = validator.Evaluate(kEntity, {.1f, 0, 0}, 1, 1.f / 60);
    EXPECT_EQ(burst.decision, MovementDecision::RejectAccel);
    EXPECT_NEAR(burst.observedAcceleration, 360.f, .001f);
    EXPECT_FLOAT_EQ(validator.GetLastKnownPosition(kEntity)->x, 0.f);
    EXPECT_EQ(validator.GetViolations(kEntity), 1u);
    EXPECT_EQ(validator.Evaluate(kEntity, {30, 0, 0}, 2, 1.f / 60).decision,
              MovementDecision::RejectTeleport);
    EXPECT_EQ(validator.Evaluate(kEntity, {}, 3, std::numeric_limits<float>::quiet_NaN()).decision,
              MovementDecision::RejectStale);
    EXPECT_EQ(validator.Evaluate(kEntity, {std::numeric_limits<float>::infinity(), 0, 0}, 4, .1f).decision,
              MovementDecision::RejectStale);
}

TEST(AuthoritativeMovementCoreTests, ServerStepsNeverBorrowSpeedFromReportTolerance)
{
    auto config = DefaultConfig();
    config.movementValidator.maxHorizontalSpeed = 1;
    config.movementValidator.maxVerticalSpeed = 2;
    config.movementValidator.toleranceBudget = 100;
    AuthoritativeMovementCore core(config);
    ASSERT_TRUE(core.RegisterActor(kClient, kEntity, {}));
    ASSERT_EQ(core.EnqueueInput(kClient, kEntity, MoveCommand(1, .6f, .8f)).decision,
              AuthoritativeMovementDecision::Queued);
    const auto report = core.Tick(1, .1f);
    ASSERT_EQ(report.results.size(), 1u);
    EXPECT_EQ(report.results[0].decision, AuthoritativeMovementDecision::Clamped);
    EXPECT_NEAR(report.results[0].finalPosition.x, .1f, 1e-6f);
    EXPECT_NEAR(report.results[0].finalPosition.y, .2f, 1e-6f);
}

TEST(AuthoritativeMovementCoreTests, AccelerationLimitsTurnsAndBrakingAsVectors)
{
    for (const float rate : {30.f, 60.f, 64.f, 120.f})
    {
        auto config = DefaultConfig();
        config.response = MovementResponse::AccelerationLimited;
        config.movementValidator.maxAcceleration = 12.f;
        config.movementValidator.toleranceBudget = 0;
        AuthoritativeMovementCore core(config);
        ASSERT_TRUE(core.RegisterActor(kClient, kEntity, {}));
        float vx = 0, vz = 0;
        const auto hz = static_cast<unsigned>(rate);
        for (unsigned n = 1; n <= 3 * hz; ++n)
        {
            auto input = MoveCommand(n, 0);
            if (n <= hz) { input.moveX = .6f; input.moveZ = .8f; }
            else if (n <= 2 * hz) { input.moveX = -.6f; input.moveZ = -.8f; }
            input.serverRecvTick = input.clientTick = n;
            ASSERT_EQ(core.EnqueueInput(kClient, kEntity, input).decision, AuthoritativeMovementDecision::Queued);
            const auto report = core.Tick(n, 1.f / rate);
            ASSERT_EQ(report.results.size(), 1u);
            const auto& step = report.results[0];
            ASSERT_EQ(step.decision, AuthoritativeMovementDecision::Accepted);
            const auto x = (step.finalPosition.x - step.previousPosition.x) * rate;
            const auto z = (step.finalPosition.z - step.previousPosition.z) * rate;
            EXPECT_LE(std::hypot(x, z), 6.0001f);
            EXPECT_LE(std::hypot(x - vx, z - vz), 12.f / rate + .0001f);
            if (n == hz) EXPECT_NEAR(std::hypot(x, z), 6.f, .0001f);
            if (n == hz + hz / 2) EXPECT_NEAR(std::hypot(x, z), 0.f, .0001f);
            if (n == 2 * hz) EXPECT_NEAR(x, -3.6f, .0001f);
            if (n == 3 * hz) EXPECT_FALSE(step.dirty);
            vx = x;
            vz = z;
        }
    }
}

TEST(AuthoritativeMovementCoreTests, SubstepsGapsAndSolvedContactsUseActorLocalVelocity)
{
    auto config = DefaultConfig();
    config.response = MovementResponse::AccelerationLimited;
    config.movementValidator.maxAcceleration = 4.f;
    AuthoritativeMovementCore core(config);
    ASSERT_TRUE(core.RegisterActor(kClient, kEntity, {}));
    ASSERT_TRUE(core.RegisterActor(kClient + 1, kEntity + 1, {}));
    for (unsigned n = 1; n <= 4; ++n)
        ASSERT_EQ(core.EnqueueInput(kClient, kEntity, MoveCommand(n)).decision, AuthoritativeMovementDecision::Queued);
    ASSERT_EQ(core.EnqueueInput(kClient + 1, kEntity + 1, MoveCommand(1)).decision, AuthoritativeMovementDecision::Queued);
    const auto batch = core.Tick(1, .25f);
    ASSERT_EQ(batch.results.size(), 5u);
    for (unsigned i = 0; i < 4; ++i)
    {
        const auto& r = batch.results[i];
        EXPECT_FLOAT_EQ((r.finalPosition.x - r.previousPosition.x) * 16.f, .25f * (i + 1));
    }
    EXPECT_TRUE(core.CommitPhysicsPosition(kClient, kEntity, {}, 1));
    ASSERT_EQ(core.EnqueueInput(kClient, kEntity, MoveCommand(5)).decision, AuthoritativeMovementDecision::Queued);
    const auto wall = core.Tick(2, .25f);
    ASSERT_EQ(wall.results.size(), 1u);
    EXPECT_FLOAT_EQ(wall.results[0].finalPosition.x, .25f);
    ASSERT_EQ(core.EnqueueInput(kClient + 1, kEntity + 1, MoveCommand(2)).decision, AuthoritativeMovementDecision::Queued);
    const auto resumed = core.Tick(3, .25f);
    ASSERT_EQ(resumed.results.size(), 1u);
    EXPECT_FLOAT_EQ(resumed.results[0].finalPosition.x, .5f);
}

TEST(AuthoritativeMovementCoreTests, FixedPointRoundoffAtUnitCircleDoesNotDropACommand)
{
    AuthoritativeMovementCore core(DefaultConfig());
    ASSERT_TRUE(core.RegisterActor(kClient, kEntity, {}));
    ASSERT_EQ(core.EnqueueInput(kClient, kEntity, MoveCommand(1, 1.f, 0.f, 24.f / 65536)).decision,
              AuthoritativeMovementDecision::Queued);
    EXPECT_EQ(core.EnqueueInput(kClient, kEntity, MoveCommand(2, 1.f, 0.f, .001f)).decision,
              AuthoritativeMovementDecision::RejectInput);
    const auto report = core.Tick(1, 1.f / 60);
    ASSERT_EQ(report.results.size(), 1u);
    const auto p = report.results[0].finalPosition;
    EXPECT_LE(std::hypot(p.x, p.z), .1000001f);
}

TEST(AuthoritativeMovementCoreTests, RebindingDropsFutureInputAndRetiresItsSequenceRange)
{
    auto config = DefaultConfig();
    config.inputQueue.alignToTick = true;
    config.inputQueue.rejectOutOfOrder = false;
    AuthoritativeMovementCore core(config);
    ASSERT_TRUE(core.RegisterActor(kClient, kEntity, {}));
    ASSERT_TRUE(core.RegisterActor(kClient + 1, kEntity + 1, {}));
    ASSERT_EQ(core.EnqueueInput(kClient, kEntity, MoveCommand(1)).decision,
              AuthoritativeMovementDecision::Queued);
    ASSERT_EQ(core.Tick(1, .25f).results.size(), 1u);

    auto pending = MoveCommand(9);
    pending.buttonMask = 1;
    pending.requestAck = true;
    pending.clientTick = 4;
    ASSERT_EQ(core.EnqueueInput(kClient, kEntity, pending).decision,
              AuthoritativeMovementDecision::Queued);
    ASSERT_EQ(core.EnqueueInput(kClient, kEntity, MoveCommand(3)).decision,
              AuthoritativeMovementDecision::Queued);
    ASSERT_EQ(core.EnqueueInput(kClient + 1, kEntity + 1, pending).decision,
              AuthoritativeMovementDecision::Queued);

    constexpr EntityId next = kEntity + 2;
    ASSERT_TRUE(core.RegisterActor(kClient, next, {10, 0, 0}));
    EXPECT_FALSE(core.GetActorPosition(kEntity));
    EXPECT_TRUE(core.ConsumeDirtyEntities().empty());
    EXPECT_EQ(core.EnqueueInput(kClient, next, MoveCommand(8)).decision,
              AuthoritativeMovementDecision::RejectQueue);
    EXPECT_TRUE(core.Tick(2, .25f).results.empty());
    const auto tick = core.Tick(4, .25f);
    ASSERT_EQ(tick.results.size(), 1u);
    EXPECT_EQ(tick.results.front().clientId, kClient + 1);
    EXPECT_TRUE(tick.results.front().requestAck);
    ExpectPosition(*core.GetActorPosition(next), 10, 0, 0);
    ASSERT_TRUE(core.RegisterActor(kClient, kEntity, {}));
    EXPECT_EQ(core.EnqueueInput(kClient, kEntity, pending).decision,
              AuthoritativeMovementDecision::RejectQueue);
    ASSERT_EQ(core.EnqueueInput(kClient, kEntity, MoveCommand(10)).decision,
              AuthoritativeMovementDecision::Queued);
    const auto fresh = core.Tick(5, .25f);
    ASSERT_EQ(fresh.results.size(), 1u);
    EXPECT_FALSE(fresh.results.front().requestAck);
    EXPECT_EQ(fresh.results.front().buttonMask, 0u);
}

TEST(AuthoritativeMovementCoreTests, RegistrationRetriesAndConflictsPreserveMotionAndQueuedEdges)
{
    auto config = DefaultConfig();
    config.response = MovementResponse::AccelerationLimited;
    config.movementValidator.maxAcceleration = 4.f;
    AuthoritativeMovementCore core(config);
    ASSERT_TRUE(core.RegisterActor(kClient, kEntity, {}));
    ASSERT_TRUE(core.RegisterActor(kClient + 1, kEntity + 1, {}));
    ASSERT_EQ(core.EnqueueInput(kClient, kEntity, MoveCommand(1)).decision,
              AuthoritativeMovementDecision::Queued);
    ASSERT_EQ(core.Tick(1, .25f).results.size(), 1u);
    auto edge = MoveCommand(2);
    edge.buttonMask = 4;
    ASSERT_EQ(core.EnqueueInput(kClient, kEntity, edge).decision, AuthoritativeMovementDecision::Queued);
    EXPECT_FALSE(core.RegisterActor(kClient, kEntity + 1, {}));
    EXPECT_TRUE(core.RegisterActor(kClient, kEntity, {100, 0, 0}));
    const auto tick = core.Tick(2, .25f);
    ASSERT_EQ(tick.results.size(), 1u);
    EXPECT_EQ(tick.results[0].buttonMask, 4u);
    ExpectPosition(tick.results[0].finalPosition, .75f, 0, 0);
    ASSERT_TRUE(core.RegisterActor(kClient, kEntity + 2, {}));
    ASSERT_EQ(core.EnqueueInput(kClient, kEntity + 2, MoveCommand(3)).decision,
              AuthoritativeMovementDecision::Queued);
    const auto switched = core.Tick(3, .25f);
    ASSERT_EQ(switched.results.size(), 1u);
    ExpectPosition(switched.results[0].finalPosition, .25f, 0, 0);
}

namespace
{
namespace NetInput = SagaEngine::Input;
using SagaEngine::Networking::Packet;
using SagaEngine::ServerAuthority::Simulation::MovementPrediction;

class MovementPredictionTests : public testing::Test
{
protected:
    NetInput::InputActionSet actions;
    NetInput::InputCommandStream stream;
    static constexpr uint64_t generation = 0x123456789abcdef0ULL;

    static Packet Decode(const std::vector<uint8_t>& bytes)
    {
        Packet packet;
        EXPECT_TRUE(Packet::Deserialize(bytes.data(), bytes.size(), packet));
        return packet;
    }

    void SetUp() override
    {
        using namespace NetInput;
        ASSERT_TRUE(actions.BindAxis("Move", ActionValueType::Axis2D,
            *ParseAxisBinding(ActionValueType::Axis2D, "Keyboard", "D", "PositiveX")));
        ASSERT_TRUE(stream.Configure(actions, {"Move", "", {}}));
        ASSERT_TRUE(stream.ReceiveZoneBinding(Decode(ZoneInputFrames::Binding(generation))));
        RawInputFrame raw;
        raw.keys = {{KeyCode::D, true}};
        actions.Advance(raw);
        stream.Sample(actions);
    }

    void Queue(uint32_t tick)
    {
        ASSERT_EQ(stream.QueueTick(tick, tick * 100), NetInput::QueueInputResult::Queued);
    }
    static Packet Ack(uint32_t sequence, uint32_t serverTick, float x, float vx = 0,
                      uint64_t binding = generation)
    {
        return Decode(NetInput::ZoneInputFrames::AcknowledgeMotion(
            sequence, serverTick, binding, {{x, 0, 0}, {vx, 0, 0}}));
    }
};
}

TEST_F(MovementPredictionTests, DelayedCorrectionReplaysSentAndBlockedCommandsOnlyOnce)
{
    MovementPrediction prediction(DefaultConfig(), .25f);
    Queue(10);
    Queue(11);
    Queue(12);
    unsigned sent = 0;
    ASSERT_EQ(stream.FlushZone([&](auto) { return ++sent < 3; }), 2u);
    prediction.Predict(stream);
    prediction.Predict(stream);
    EXPECT_EQ(prediction.Sequence(), 3u);
    ExpectPosition(prediction.Current().position, 4.5f, 0, 0);
    const auto first = Ack(1, 40, 5);
    ASSERT_TRUE(prediction.Reconcile(stream, first));
    ExpectPosition(prediction.Current().position, 8, 0, 0);
    EXPECT_EQ(prediction.Current().tick, 12u);
    EXPECT_EQ(prediction.Corrections(), 1u);
    EXPECT_EQ(prediction.Replayed(), 2u);
    EXPECT_EQ(stream.History().GetUnackedCount(), 1u);
    EXPECT_EQ(stream.History().GetPendingCount(), 1u);
    EXPECT_FALSE(prediction.Reconcile(stream, first));
    EXPECT_FALSE(prediction.Reconcile(stream, Ack(2, 39, 100)));
    ASSERT_TRUE(prediction.Reconcile(stream, Ack(2, 41, 6.5f)));
    EXPECT_EQ(prediction.Corrections(), 1u);
    ExpectPosition(prediction.Current().position, 8, 0, 0);
    ASSERT_EQ(stream.FlushZone([](auto) { return true; }), 1u);
    ASSERT_TRUE(prediction.Reconcile(stream, Ack(3, 42, 8)));
    EXPECT_EQ(prediction.Confirmed(), 3u);
    EXPECT_EQ(prediction.Replayed(), 2u);
}

TEST_F(MovementPredictionTests, VelocityAloneCanInvalidateFutureMotionAndAGapStopsAcceleration)
{
    auto config = DefaultConfig();
    config.response = MovementResponse::AccelerationLimited;
    config.movementValidator.maxAcceleration = 4.f;
    MovementPrediction prediction(config, .25f);
    Queue(1);
    Queue(2);
    ASSERT_EQ(stream.FlushZone([](auto) { return true; }), 2u);
    prediction.Predict(stream);
    ExpectPosition(prediction.Current().position, .75f, 0, 0);
    ASSERT_TRUE(prediction.Reconcile(stream, Ack(1, 7, .25f, 0)));
    ExpectPosition(prediction.Current().position, .5f, 0, 0);
    EXPECT_EQ(prediction.Replayed(), 1u);
    Queue(5);
    prediction.Predict(stream);
    ExpectPosition(prediction.Current().position, .75f, 0, 0);
    EXPECT_FLOAT_EQ(prediction.Current().velocity.x, 1.f);
}

TEST_F(MovementPredictionTests, InvalidFramesDoNotRetireCommandsOrContaminateTheNextActor)
{
    using NetInput::ZoneInputFrames;
    MovementPrediction prediction(DefaultConfig(), .25f);
    Queue(1);
    ASSERT_EQ(stream.FlushZone([](auto) { return true; }), 1u);
    prediction.Predict(stream);
    EXPECT_FALSE(prediction.Reconcile(stream, Ack(1, 1, std::numeric_limits<float>::quiet_NaN())));
    EXPECT_FALSE(prediction.Reconcile(stream, Ack(1, 1, 0, std::numeric_limits<float>::infinity())));
    EXPECT_FALSE(prediction.Reconcile(stream, Ack(1, 1, 0, 0, generation - 1)));
    EXPECT_FALSE(prediction.Reconcile(stream, Ack(2, 1, 0)));
    EXPECT_FALSE(prediction.Reconcile(stream, Decode(ZoneInputFrames::Acknowledge(1, 1, generation))));
    auto extra = Ack(1, 1, 0);
    ASSERT_TRUE(extra.Write(uint8_t{1}));
    EXPECT_FALSE(prediction.Reconcile(stream, extra));
    EXPECT_EQ(stream.LastAck(), 0u);
    EXPECT_EQ(stream.History().GetUnackedCount(), 1u);
    ExpectPosition(prediction.Current().position, 1.5f, 0, 0);

    ASSERT_TRUE(stream.ReceiveZoneBinding(Decode(ZoneInputFrames::Binding(generation + 1))));
    Queue(2);
    ASSERT_EQ(stream.FlushZone([](auto) { return true; }), 1u);
    prediction.Predict(stream);
    EXPECT_FALSE(prediction.Reconcile(stream, Ack(1, 2, 99)));
    ExpectPosition(prediction.Current().position, 0, 0, 0);
    ASSERT_TRUE(prediction.Reconcile(stream, Ack(2, 3, 7, 0, generation + 1)));
    ExpectPosition(prediction.Current().position, 7, 0, 0);
    EXPECT_EQ(prediction.Replayed(), 0u);
}

TEST_F(MovementPredictionTests, FullHistoryCumulativeAckWithSparseTicksKeepsTheEntireSuffix)
{
    MovementPrediction prediction(DefaultConfig(), .25f);
    for (uint32_t n = 1; n <= NetInput::kMaxUnackedCommands; ++n) Queue(256 * n);
    ASSERT_TRUE(stream.History().IsFull());
    ASSERT_EQ(stream.FlushZone([](auto) { return true; }), NetInput::kMaxUnackedCommands);
    prediction.Predict(stream);
    ASSERT_TRUE(prediction.Reconcile(stream, Ack(200, 70000, 300.5f)));
    EXPECT_EQ(prediction.Replayed(), 56u);
    ExpectPosition(prediction.Current().position, 384.5f, 0, 0);
    ASSERT_TRUE(prediction.Reconcile(stream, Ack(256, 70100, 384.5f)));
    EXPECT_EQ(prediction.Corrections(), 1u);
    EXPECT_EQ(stream.History().GetUnackedCount(), 0u);
}
