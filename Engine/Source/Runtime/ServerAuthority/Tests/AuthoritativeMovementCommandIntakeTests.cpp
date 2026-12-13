// SPDX-License-Identifier: MPL-2.0
/// @file AuthoritativeMovementCommandIntakeTests.cpp
/// @brief Unit tests for normalized authoritative movement command intake.

#include "SagaEngine/ServerAuthority/Simulation/AuthoritativeMovementCommandIntake.h"

#include "SagaEngine/Input/Commands/InputCommandSerializer.h"
#include "SagaEngine/Input/Networking/InputCommandStream.h"

#include <gtest/gtest.h>

#include <array>
#include <vector>

namespace
{

using SagaEngine::Input::FixedFromFloat;
using SagaEngine::Input::InputCommand;
using SagaEngine::Input::InputCommandSerializer;
using SagaEngine::Input::MakeInputCommand;
using SagaEngine::Networking::PacketType;
using SagaEngine::ServerAuthority::Simulation::AuthoritativeMovementCommandIntake;
using SagaEngine::ServerAuthority::Simulation::AuthoritativeMovementCommandIntakeConfig;
using SagaEngine::ServerAuthority::Simulation::AuthoritativeMovementCommandIntakeDecision;
using SagaEngine::ServerAuthority::Simulation::AuthoritativeMovementCommandPacketView;
using SagaEngine::ServerAuthority::Simulation::AuthoritativeMovementDecision;
using SagaEngine::ServerAuthority::Simulation::ClientId;
using SagaEngine::ServerAuthority::Simulation::EntityId;
using SagaEngine::ServerAuthority::Simulation::Vector3;

constexpr ClientId kClient = 21;
constexpr EntityId kEntity = 909;

AuthoritativeMovementCommandIntakeConfig DefaultConfig()
{
    AuthoritativeMovementCommandIntakeConfig config;
    config.inputAdapter.movementCore.movementUnitsPerSecond = 6.0f;
    config.inputAdapter.movementCore.maxInputMagnitude = 1.0f;
    config.inputAdapter.movementCore.maxCommandsPerClientPerTick = 8;
    config.inputAdapter.movementCore.movementValidator.maxHorizontalSpeed = 12.0f;
    config.inputAdapter.movementCore.movementValidator.maxVerticalSpeed = 12.0f;
    config.inputAdapter.movementCore.movementValidator.maxAcceleration = 40.0f;
    config.inputAdapter.movementCore.movementValidator.teleportDistance = 20.0f;
    return config;
}

InputCommand NetworkCommand(std::uint32_t sequence,
                            float         moveX,
                            float         moveY,
                            std::uint32_t simulationTick = 1)
{
    auto command = MakeInputCommand(sequence, simulationTick, 1234);
    command.moveX = FixedFromFloat(moveX);
    command.moveY = FixedFromFloat(moveY);
    return command;
}

InputCommandSerializer::WireBuffer Serialize(const InputCommand& command)
{
    return InputCommandSerializer::Serialize(command);
}

AuthoritativeMovementCommandPacketView InputPacket(
    ClientId clientId,
    const std::uint8_t* payload,
    std::size_t payloadSize,
    std::uint64_t serverTick = 1,
    std::uint64_t recvTimeUnixMs = 5678)
{
    AuthoritativeMovementCommandPacketView packet;
    packet.clientId = clientId;
    packet.packetType = PacketType::InputCommand;
    packet.payload = payload;
    packet.payloadSize = payloadSize;
    packet.serverTick = serverTick;
    packet.recvTimeUnixMs = recvTimeUnixMs;
    return packet;
}

void ExpectPosition(const Vector3& position, float x, float y, float z)
{
    EXPECT_FLOAT_EQ(position.x, x);
    EXPECT_FLOAT_EQ(position.y, y);
    EXPECT_FLOAT_EQ(position.z, z);
}

} // anonymous namespace

TEST(AuthoritativeMovementCommandIntakeTests, ValidInputPacketForwardsAndMutatesOnlyOnTick)
{
    AuthoritativeMovementCommandIntake intake(DefaultConfig());
    ASSERT_TRUE(intake.RegisterActor(kClient, kEntity, Vector3{0.0f, 0.0f, 0.0f}));

    const auto bytes = Serialize(NetworkCommand(1, 0.0f, 1.0f));
    const auto result = intake.HandlePacket(
        InputPacket(kClient, bytes.data(), bytes.size()));

    EXPECT_EQ(result.decision, AuthoritativeMovementCommandIntakeDecision::Forwarded);
    EXPECT_EQ(result.decodedSequence, 1u);
    ASSERT_TRUE(result.movementResult.has_value());
    EXPECT_EQ(result.movementResult->decision, AuthoritativeMovementDecision::Queued);
    EXPECT_FALSE(result.movementResult->mutated);
    EXPECT_FALSE(result.movementResult->dirty);

    auto beforeTick = intake.GetActorPosition(kEntity);
    ASSERT_TRUE(beforeTick.has_value());
    ExpectPosition(*beforeTick, 0.0f, 0.0f, 0.0f);

    const auto report = intake.Tick(1, 1.0f);

    ASSERT_EQ(report.results.size(), 1u);
    EXPECT_EQ(report.results[0].decision, AuthoritativeMovementDecision::Accepted);
    EXPECT_TRUE(report.results[0].mutated);
    EXPECT_TRUE(report.results[0].dirty);

    auto afterTick = intake.GetActorPosition(kEntity);
    ASSERT_TRUE(afterTick.has_value());
    ExpectPosition(*afterTick, 0.0f, 0.0f, 6.0f);
}

TEST(AuthoritativeMovementCommandIntakeTests, NonInputPacketIsIgnored)
{
    AuthoritativeMovementCommandIntake intake(DefaultConfig());
    ASSERT_TRUE(intake.RegisterActor(kClient, kEntity, Vector3{0.0f, 0.0f, 0.0f}));

    const auto bytes = Serialize(NetworkCommand(1, 1.0f, 0.0f));
    auto packet = InputPacket(kClient, bytes.data(), bytes.size());
    packet.packetType = PacketType::KeepAlive;

    const auto result = intake.HandlePacket(packet);

    EXPECT_EQ(result.decision, AuthoritativeMovementCommandIntakeDecision::IgnoredNonInput);
    EXPECT_FALSE(result.movementResult.has_value());
    EXPECT_TRUE(intake.Tick(1, 1.0f).results.empty());
}

TEST(AuthoritativeMovementCommandIntakeTests, MalformedPayloadSizeRejectsWithoutEnqueue)
{
    AuthoritativeMovementCommandIntake intake(DefaultConfig());
    ASSERT_TRUE(intake.RegisterActor(kClient, kEntity, Vector3{0.0f, 0.0f, 0.0f}));

    const std::array<std::uint8_t, 3> malformed{1, 2, 3};
    const auto result = intake.HandlePacket(
        InputPacket(kClient, malformed.data(), malformed.size()));

    EXPECT_EQ(result.decision, AuthoritativeMovementCommandIntakeDecision::MalformedInput);
    EXPECT_FALSE(result.movementResult.has_value());
    EXPECT_TRUE(intake.Tick(1, 1.0f).results.empty());
}

TEST(AuthoritativeMovementCommandIntakeTests, NullInputPayloadRejectsWithoutEnqueue)
{
    AuthoritativeMovementCommandIntake intake(DefaultConfig());

    const auto result = intake.HandlePacket(
        InputPacket(kClient, nullptr, InputCommandSerializer::kWireSize));

    EXPECT_EQ(result.decision, AuthoritativeMovementCommandIntakeDecision::MalformedInput);
    EXPECT_FALSE(result.movementResult.has_value());
}

TEST(AuthoritativeMovementCommandIntakeTests, SerializerVersionMismatchIsMalformed)
{
    AuthoritativeMovementCommandIntake intake(DefaultConfig());
    ASSERT_TRUE(intake.RegisterActor(kClient, kEntity, Vector3{0.0f, 0.0f, 0.0f}));

    auto command = NetworkCommand(1, 1.0f, 0.0f);
    command.version = 255;
    const auto bytes = Serialize(command);

    const auto result = intake.HandlePacket(
        InputPacket(kClient, bytes.data(), bytes.size()));

    EXPECT_EQ(result.decision, AuthoritativeMovementCommandIntakeDecision::MalformedInput);
    EXPECT_FALSE(result.movementResult.has_value());
    EXPECT_TRUE(intake.Tick(1, 1.0f).results.empty());
}

TEST(AuthoritativeMovementCommandIntakeTests, UnknownClientReachesAdapterRejection)
{
    AuthoritativeMovementCommandIntake intake(DefaultConfig());
    const auto bytes = Serialize(NetworkCommand(7, 1.0f, 0.0f));

    const auto result = intake.HandlePacket(
        InputPacket(kClient, bytes.data(), bytes.size()));

    EXPECT_EQ(result.decision, AuthoritativeMovementCommandIntakeDecision::Forwarded);
    EXPECT_EQ(result.decodedSequence, 7u);
    ASSERT_TRUE(result.movementResult.has_value());
    EXPECT_EQ(result.movementResult->decision,
              AuthoritativeMovementDecision::RejectUnknownClient);
    EXPECT_TRUE(intake.Tick(1, 1.0f).results.empty());
}

TEST(AuthoritativeMovementCommandIntakeTests, DuplicateCommandReachesCoreQueueRejection)
{
    AuthoritativeMovementCommandIntake intake(DefaultConfig());
    ASSERT_TRUE(intake.RegisterActor(kClient, kEntity, Vector3{0.0f, 0.0f, 0.0f}));

    const auto bytes = Serialize(NetworkCommand(1, 1.0f, 0.0f));

    const auto first = intake.HandlePacket(InputPacket(kClient, bytes.data(), bytes.size()));
    const auto duplicate = intake.HandlePacket(InputPacket(kClient, bytes.data(), bytes.size()));

    ASSERT_TRUE(first.movementResult.has_value());
    ASSERT_TRUE(duplicate.movementResult.has_value());
    EXPECT_EQ(first.movementResult->decision, AuthoritativeMovementDecision::Queued);
    EXPECT_EQ(duplicate.movementResult->decision, AuthoritativeMovementDecision::RejectQueue);

    const auto report = intake.Tick(1, 1.0f);
    ASSERT_EQ(report.results.size(), 1u);
    EXPECT_EQ(report.results[0].inputSequence, 1u);
}

TEST(AuthoritativeMovementCommandIntakeTests, DirtyEntitiesPassThroughAfterTick)
{
    AuthoritativeMovementCommandIntake intake(DefaultConfig());
    ASSERT_TRUE(intake.RegisterActor(kClient, kEntity, Vector3{0.0f, 0.0f, 0.0f}));

    const auto bytes = Serialize(NetworkCommand(1, 1.0f, 0.0f));
    ASSERT_EQ(intake.HandlePacket(
                  InputPacket(kClient, bytes.data(), bytes.size())).decision,
              AuthoritativeMovementCommandIntakeDecision::Forwarded);

    const auto report = intake.Tick(1, 1.0f);

    ASSERT_EQ(report.dirtyEntityIds.size(), 1u);
    EXPECT_EQ(report.dirtyEntityIds[0], kEntity);

    const auto dirty = intake.ConsumeDirtyEntities();
    ASSERT_EQ(dirty.size(), 1u);
    EXPECT_EQ(dirty[0], kEntity);
}

TEST(AuthoritativeMovementCommandIntakeTests, PacketsCannotReplayOnAnotherActorButReconnectCanRestart)
{
    AuthoritativeMovementCommandIntake intake(DefaultConfig());
    auto send = [&](std::uint32_t sequence, std::uint32_t tick = 1)
    {
        const auto bytes = Serialize(NetworkCommand(sequence, 1, 0, tick));
        return intake.HandlePacket(InputPacket(kClient, bytes.data(), bytes.size())).movementResult.value();
    };
    ASSERT_TRUE(intake.RegisterActor(kClient, kEntity, {}));
    ASSERT_EQ(send(15).decision, AuthoritativeMovementDecision::Queued);
    ASSERT_EQ(intake.Tick(1, .25f).results.size(), 1u);
    ASSERT_EQ(send(1000, 500).decision, AuthoritativeMovementDecision::RejectQueue);
    ASSERT_TRUE(intake.RegisterActor(kClient, kEntity + 1, {}));
    EXPECT_EQ(send(15).decision, AuthoritativeMovementDecision::RejectQueue);
    EXPECT_EQ(send(14).decision, AuthoritativeMovementDecision::RejectQueue);
    EXPECT_EQ(send(16).decision, AuthoritativeMovementDecision::Queued);
    const auto tick = intake.Tick(2, .25f);
    ASSERT_EQ(tick.results.size(), 1u);
    EXPECT_EQ(tick.results.front().entityId, kEntity + 1);
    EXPECT_EQ(tick.results.front().inputSequence, 16u);

    intake.UnregisterActor(kClient);
    EXPECT_EQ(send(17).decision, AuthoritativeMovementDecision::RejectUnknownClient);
    ASSERT_TRUE(intake.RegisterActor(kClient, kEntity, {}));
    EXPECT_EQ(send(1).decision, AuthoritativeMovementDecision::Queued);
}

TEST(AuthoritativeMovementCommandIntakeTests, FirstDeliveryAfterHandoffCannotMoveReusedActorOrAdvanceSequence)
{
    using SagaEngine::Input::ZoneInputFrames;
    auto config = DefaultConfig();
    config.inputAdapter.requireInputBinding = true;
    AuthoritativeMovementCommandIntake intake(config);
    const auto send = [&](uint64_t generation, uint32_t sequence) {
        auto command = NetworkCommand(sequence, 1, 0);
        command.flags = SagaEngine::Input::kRequestInputAck;
        const auto bytes = ZoneInputFrames::EncodeBound(command, generation);
        constexpr auto header = SagaEngine::Networking::kServerPacketFrameHeaderSize;
        return intake.HandlePacket(InputPacket(kClient, bytes.data() + header, bytes.size() - header))
            .movementResult.value().decision;
    };

    ASSERT_TRUE(intake.RegisterActor(kClient, kEntity, {}));
    const auto first = intake.InputGeneration(kClient);
    ASSERT_NE(first, 0u);
    ASSERT_TRUE(intake.RegisterActor(kClient + 1, kEntity + 1, {}));
    const auto other = intake.InputGeneration(kClient + 1);
    ASSERT_NE(other, first);
    EXPECT_TRUE(intake.RegisterActor(kClient, kEntity, {}));
    EXPECT_FALSE(intake.RegisterActor(kClient, kEntity + 1, {}));
    EXPECT_EQ(intake.InputGeneration(kClient), first);
    ASSERT_EQ(send(first, 1), AuthoritativeMovementDecision::Queued);
    ASSERT_TRUE(intake.RegisterActor(kClient, kEntity + 2, {}));
    const auto second = intake.InputGeneration(kClient);
    EXPECT_GT(second, first);
    EXPECT_EQ(send(first, 500), AuthoritativeMovementDecision::RejectBinding);
    EXPECT_EQ(send(other, 501), AuthoritativeMovementDecision::RejectBinding);
    EXPECT_TRUE(intake.Tick(1, .25f).results.empty());

    ASSERT_TRUE(intake.RegisterActor(kClient, kEntity, {}));
    const auto third = intake.InputGeneration(kClient);
    EXPECT_GT(third, second);
    EXPECT_EQ(send(first, 502), AuthoritativeMovementDecision::RejectBinding);
    EXPECT_EQ(send(second, 503), AuthoritativeMovementDecision::RejectBinding);
    const auto legacy = Serialize(NetworkCommand(504, 1, 0));
    const auto unbound = intake.HandlePacket(InputPacket(kClient, legacy.data(), legacy.size()));
    ASSERT_TRUE(unbound.movementResult);
    EXPECT_EQ(unbound.movementResult->decision, AuthoritativeMovementDecision::RejectBinding);
    ASSERT_EQ(send(third, 2), AuthoritativeMovementDecision::Queued);
    const auto report = intake.Tick(2, .25f);
    ASSERT_EQ(report.results.size(), 1u);
    EXPECT_EQ(report.results.front().inputSequence, 2u);
    EXPECT_EQ(report.results.front().inputGeneration, third);
    EXPECT_TRUE(report.results.front().requestAck);
    ExpectPosition(report.results.front().finalPosition, 1.5f, 0, 0);

    intake.UnregisterActor(kClient);
    EXPECT_EQ(intake.InputGeneration(kClient), 0u);
    ASSERT_TRUE(intake.RegisterActor(kClient, kEntity, {}));
    EXPECT_EQ(send(third, 1000), AuthoritativeMovementDecision::RejectBinding);
    EXPECT_EQ(send(intake.InputGeneration(kClient), 1), AuthoritativeMovementDecision::Queued);
}
