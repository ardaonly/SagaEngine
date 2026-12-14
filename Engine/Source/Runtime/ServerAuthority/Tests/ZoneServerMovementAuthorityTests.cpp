// SPDX-License-Identifier: MPL-2.0
/// @file ZoneServerMovementAuthorityTests.cpp
/// @brief Tests for ZoneServer authoritative movement intake wiring.

#include "SagaEngine/ServerAuthority/ZoneServer.h"
#include "SagaEngine/ServerAuthority/Simulation/MovementPrediction.h"

#include "SagaEngine/Input/Commands/InputCommandSerializer.h"

#include "SagaEngine/Input/Replay/InputReplay.h"

#include <gtest/gtest.h>
#include <asio.hpp>
#include <chrono>
#include <thread>

#include <cstring>
#include <cstdint>
#include <vector>

namespace
{

using SagaEngine::Input::FixedFromFloat;
using SagaEngine::Input::InputCommand;
using SagaEngine::Input::InputCommandSerializer;
using SagaEngine::Input::MakeInputCommand;
using SagaEngine::Networking::ClientId;
using SagaEngine::Networking::PacketType;
using SagaEngine::ServerAuthority::Simulation::ActorOwnershipResult;
using SagaEngine::ServerAuthority::Simulation::AuthoritativeMovementCommandIntakeDecision;
using SagaEngine::ServerAuthority::Simulation::AuthoritativeMovementDecision;
using SagaEngine::ServerAuthority::Simulation::EntityId;
using SagaEngine::ServerAuthority::Simulation::Vector3;
using SagaEngine::ServerAuthority::IZoneServerListener;
using SagaEngine::Networking::NormalizedServerPacketView;
using SagaEngine::Networking::ServerPacketNormalizationStatus;
using SagaEngine::ServerAuthority::ZoneServer;
using SagaEngine::ServerAuthority::ZoneServerConfig;

constexpr ClientId kClient = 31;
constexpr EntityId kEntity = 7001;

std::vector<std::uint8_t> MakeFrame(PacketType packetType,
                                    const std::vector<std::uint8_t>& payload)
{
    std::vector<std::uint8_t> frame(
        SagaEngine::Networking::kServerPacketFrameHeaderSize + payload.size());

    const std::uint16_t magic =
        SagaEngine::Networking::kServerPacketFrameMagic;
    const std::uint32_t bodyLength =
        static_cast<std::uint32_t>(payload.size());

    std::memcpy(frame.data(), &magic, sizeof(magic));
    frame[2] = static_cast<std::uint8_t>(packetType);
    frame[3] = 0;
    std::memcpy(frame.data() + 4, &bodyLength, sizeof(bodyLength));
    if (!payload.empty())
    {
        std::memcpy(
            frame.data() + SagaEngine::Networking::kServerPacketFrameHeaderSize,
            payload.data(),
            payload.size());
    }

    return frame;
}

ZoneServerConfig TestConfig()
{
    ZoneServerConfig config;
    config.requireInputBinding = false; // Exercise legacy framing.
    config.bindAddress = "127.0.0.1";
    config.port = 0;
    config.zoneId = 12;
    config.zoneName = "movement-authority-test";
    config.enableDetailedPacketLog = false;
    return config;
}

InputCommand NetworkCommand(std::uint32_t sequence,
                            float moveX,
                            float moveY,
                            std::uint32_t simulationTick = 1)
{
    auto command = MakeInputCommand(sequence, simulationTick, 1234);
    command.moveX = FixedFromFloat(moveX);
    command.moveY = FixedFromFloat(moveY);
    return command;
}

std::vector<std::uint8_t> SerializeCommand(const InputCommand& command)
{
    const auto bytes = InputCommandSerializer::Serialize(command);
    return std::vector<std::uint8_t>(bytes.begin(), bytes.end());
}

void ExpectPosition(const Vector3& position, float x, float y, float z)
{
    EXPECT_FLOAT_EQ(position.x, x);
    EXPECT_FLOAT_EQ(position.y, y);
    EXPECT_FLOAT_EQ(position.z, z);
}

struct PacketObserver final : IZoneServerListener
{
    void OnInboundPacketNormalized(
        const NormalizedServerPacketView& packet) override
    {
        ++callCount;
        packetType = packet.packetType;
    }

    int callCount{0};
    PacketType packetType{PacketType::Invalid};
};

} // namespace

TEST(ZoneServerMovementAuthorityTests, RegisteredActorInputMutatesOnlyAfterTick)
{
    ZoneServer server(TestConfig());
    ASSERT_EQ(server.RegisterControlledActor(
                  kClient,
                  kEntity,
                  Vector3{0.0f, 0.0f, 0.0f}),
              ActorOwnershipResult::Registered);

    const auto payload = SerializeCommand(NetworkCommand(1, 0.0f, 1.0f));
    const auto frame = MakeFrame(PacketType::InputCommand, payload);

    const auto status = server.ProcessRawInboundPacketForTesting(
        kClient,
        frame.data(),
        frame.size());

    EXPECT_EQ(status, ServerPacketNormalizationStatus::Success);

    const auto intake = server.GetLastMovementIntakeResultForTesting();
    ASSERT_TRUE(intake.has_value());
    EXPECT_EQ(intake->decision, AuthoritativeMovementCommandIntakeDecision::Forwarded);
    ASSERT_TRUE(intake->movementResult.has_value());
    EXPECT_EQ(intake->movementResult->decision, AuthoritativeMovementDecision::Queued);

    const auto beforeTick = server.GetControlledActorPositionForTesting(kEntity);
    ASSERT_TRUE(beforeTick.has_value());
    ExpectPosition(*beforeTick, 0.0f, 0.0f, 0.0f);

    const auto report = server.TickMovementForTesting(1, 1.0);
    ASSERT_EQ(report.results.size(), 1u);
    EXPECT_EQ(report.results[0].decision, AuthoritativeMovementDecision::Accepted);
    EXPECT_TRUE(report.results[0].mutated);
    EXPECT_TRUE(report.results[0].dirty);

    const auto afterTick = server.GetControlledActorPositionForTesting(kEntity);
    ASSERT_TRUE(afterTick.has_value());
    ExpectPosition(*afterTick, 0.0f, 0.0f, 6.0f);
}

TEST(ZoneServerMovementAuthorityTests, UnknownClientInputRejects)
{
    ZoneServer server(TestConfig());

    const auto payload = SerializeCommand(NetworkCommand(7, 1.0f, 0.0f));
    const auto frame = MakeFrame(PacketType::InputCommand, payload);

    const auto status = server.ProcessRawInboundPacketForTesting(
        kClient,
        frame.data(),
        frame.size());

    EXPECT_EQ(status, ServerPacketNormalizationStatus::Success);

    const auto intake = server.GetLastMovementIntakeResultForTesting();
    ASSERT_TRUE(intake.has_value());
    EXPECT_EQ(intake->decision, AuthoritativeMovementCommandIntakeDecision::Forwarded);
    ASSERT_TRUE(intake->movementResult.has_value());
    EXPECT_EQ(intake->movementResult->decision,
              AuthoritativeMovementDecision::RejectUnknownClient);
    EXPECT_TRUE(server.TickMovementForTesting(1, 1.0).results.empty());
}

TEST(ZoneServerMovementAuthorityTests, MalformedFrameRejectsBeforeIntake)
{
    ZoneServer server(TestConfig());

    auto frame = MakeFrame(PacketType::InputCommand, {0x01});
    frame[0] ^= 0xFF;

    const auto status = server.ProcessRawInboundPacketForTesting(
        kClient,
        frame.data(),
        frame.size());

    EXPECT_EQ(status, ServerPacketNormalizationStatus::BadMagic);
    EXPECT_FALSE(server.GetLastMovementIntakeResultForTesting().has_value());
    EXPECT_EQ(server.GetStats().totalPacketsRejected.load(), 1u);
}

TEST(ZoneServerMovementAuthorityTests, NonInputFrameNormalizesButDoesNotEnqueue)
{
    ZoneServer server(TestConfig());
    PacketObserver observer;
    server.AddListener(&observer);
    ASSERT_EQ(server.RegisterControlledActor(
                  kClient,
                  kEntity,
                  Vector3{1.0f, 2.0f, 3.0f}),
              ActorOwnershipResult::Registered);

    const auto frame = MakeFrame(PacketType::KeepAlive, {0x01, 0x02});

    const auto status = server.ProcessRawInboundPacketForTesting(
        kClient,
        frame.data(),
        frame.size());

    EXPECT_EQ(status, ServerPacketNormalizationStatus::Success);
    EXPECT_EQ(observer.callCount, 1);
    EXPECT_EQ(observer.packetType, PacketType::KeepAlive);
    EXPECT_FALSE(server.GetLastMovementIntakeResultForTesting().has_value());
    EXPECT_TRUE(server.TickMovementForTesting(1, 1.0).results.empty());

    const auto position = server.GetControlledActorPositionForTesting(kEntity);
    ASSERT_TRUE(position.has_value());
    ExpectPosition(*position, 1.0f, 2.0f, 3.0f);
}

TEST(ZoneServerMovementAuthorityTests, OrderedActionsReachOnlyTheOwnedActorAtTheTargetTick)
{
    using namespace SagaEngine::Input;
    struct Observer final : IZoneServerListener
    {
        std::vector<SagaEngine::ServerAuthority::Simulation::AuthoritativeMovementResult> events;
        void OnPlayerInput(const SagaEngine::ServerAuthority::Simulation::AuthoritativeMovementResult& result) override
        { events.push_back(result); }
    } observer;
    ZoneServer server(TestConfig());
    server.AddListener(&observer);
    ASSERT_EQ(server.RegisterControlledActor(kClient, kEntity, {}), ActorOwnershipResult::Registered);
    ASSERT_EQ(server.RegisterControlledActor(kClient + 1, kEntity + 1, {}), ActorOwnershipResult::Registered);
    InputActionSet actions;
    ASSERT_TRUE(actions.BindAxis("Move", ActionValueType::Axis2D,
        *ParseAxisBinding(ActionValueType::Axis2D, "Gamepad", "LeftStick", "", {0.f})));
    ASSERT_TRUE(actions.BindAxis("Look", ActionValueType::Axis2D,
        *ParseAxisBinding(ActionValueType::Axis2D, "Gamepad", "RightStick", "", {0.f})));
    ASSERT_TRUE(actions.Bind("Use", KeyCode::E));
    ASSERT_TRUE(actions.BindInteraction("Tap", InteractionType::Tap, {"Use"}, 200));
    InputCommandStream stream;
    ASSERT_TRUE(stream.Configure(actions, {"Move", "Look", {{"Tap", kButtonInteract}}}));
    RawInputFrame raw;
    raw.keys = {{KeyCode::E, true, false, {}, 100}, {KeyCode::E, false, false, {}, 200}};
    raw.gamepadAxes = {{3, GamepadAxis::LeftY, -0.5f, 300}, {3, GamepadAxis::RightX, 0.25f, 400}};
    actions.Advance(raw);
    stream.Sample(actions);
    ASSERT_EQ(stream.QueueTick(2, 500), QueueInputResult::Queued);
    ASSERT_EQ(stream.QueueTick(3, 600), QueueInputResult::Queued);
    std::vector<std::vector<uint8_t>> wire;
    ASSERT_EQ(stream.FlushZone([&](auto bytes) {
        wire.emplace_back(bytes.begin(), bytes.end());
        return true;
    }), 2u);
    const auto deliver = [&](size_t index) {
        EXPECT_EQ(server.ProcessRawInboundPacketForTesting(kClient, wire[index].data(), wire[index].size()),
                  ServerPacketNormalizationStatus::Success);
    };
    deliver(1);
    deliver(0);
    deliver(0);
    ASSERT_TRUE(server.TickMovementForTesting(1, 1.0).results.empty());
    EXPECT_TRUE(observer.events.empty());
    const auto report = server.TickMovementForTesting(2, 1.0);
    ASSERT_EQ(report.results.size(), 1u);
    ASSERT_EQ(observer.events.size(), 1u);
    const auto& first = observer.events.front();
    EXPECT_EQ(first.clientId, kClient);
    EXPECT_EQ(first.entityId, kEntity);
    EXPECT_EQ(first.inputSequence, 1u);
    EXPECT_EQ(first.buttonMask, kButtonInteract);
    EXPECT_FLOAT_EQ(first.lookYaw, 0.25f);
    EXPECT_TRUE(first.requestAck);
    ExpectPosition(first.finalPosition, 0.f, 0.f, -3.f);
    EXPECT_EQ(server.GetPendingMovementDirtyReplicationIntentCountForTesting(), 1u);
    EXPECT_TRUE(stream.ReceiveZoneAck(ZoneInputFrames::Acknowledge(1, 2)));
    EXPECT_EQ(stream.History().GetUnackedCount(), 1u);
    deliver(0);
    ASSERT_EQ(server.TickMovementForTesting(3, 1.0).results.size(), 1u);
    ASSERT_EQ(observer.events.size(), 2u);
    EXPECT_EQ(observer.events.back().buttonMask, 0u);
    ExpectPosition(observer.events.back().finalPosition, 0.f, 0.f, -6.f);
    ExpectPosition(*server.GetControlledActorPositionForTesting(kEntity + 1), 0.f, 0.f, 0.f);
    EXPECT_TRUE(server.TickMovementForTesting(4, 1.0).results.empty());
    server.RemoveListener(&observer);
}

TEST(ZoneServerMovementAuthorityTests, RecordedFramesReproduceEveryAuthoritativeStepWithoutDevicePolling)
{
    using namespace SagaEngine::Input;
    using Result = SagaEngine::ServerAuthority::Simulation::AuthoritativeMovementResult;
    struct Observer final : IZoneServerListener
    {
        std::vector<Result> accepted;
        void OnPlayerInput(const Result& result) override { accepted.push_back(result); }
    } original, repeated;
    auto config = TestConfig();
    config.tickRateHz = 60;
    config.ioThreadCount = 1;
    ZoneServer live(config);
    ZoneServer playback(config);
    ASSERT_TRUE(live.Initialize());
    ASSERT_TRUE(playback.Initialize());
    live.AddListener(&original);
    playback.AddListener(&repeated);
    ASSERT_EQ(live.RegisterControlledActor(kClient, kEntity, {}), ActorOwnershipResult::Registered);
    ASSERT_EQ(playback.RegisterControlledActor(kClient, kEntity, {}), ActorOwnershipResult::Registered);
    InputActionSet actions;
    ASSERT_TRUE(actions.BindAxis("Move", ActionValueType::Axis2D,
        *ParseAxisBinding(ActionValueType::Axis2D, "Gamepad", "LeftStick", "", {0.f})));
    ASSERT_TRUE(actions.BindAxis("Look", ActionValueType::Axis2D,
        *ParseAxisBinding(ActionValueType::Axis2D, "Gamepad", "RightStick", "", {0.f})));
    ASSERT_TRUE(actions.Bind("Use", KeyCode::E));
    InputCommandStream stream;
    ASSERT_TRUE(stream.Configure(actions, {"Move", "Look", {{"Use", kButtonInteract}}}));
    InputReplay capture;
    ASSERT_EQ(capture.Record(stream, 60), ReplayResult::Ok);
    // Every valid stick transition must survive, including turn and magnitude changes.
    std::vector<SagaEngine::ServerAuthority::Simulation::Vector3> positions;
    std::vector<size_t> eventCounts;
    for (uint32_t tick = 1; tick <= 120; ++tick)
    {
        RawInputFrame raw;
        const auto time = uint64_t{tick} * 16667;
        raw.frameTimestampUs = time;
        raw.gamepadAxes = {{1, GamepadAxis::LeftX, tick <= 60 ? 0.75f : -0.25f, time},
                           {1, GamepadAxis::LeftY, tick % 3 ? 0.25f : -0.5f, time},
                           {1, GamepadAxis::RightX, tick % 2 ? 0.125f : -0.125f, time}};
        if (tick % 7 == 0) raw.keys = {{KeyCode::E, true}, {KeyCode::E, false}};
        actions.Advance(raw);
        stream.Sample(actions);
        ASSERT_EQ(capture.QueueTick(stream, tick, time, 60), QueueInputResult::Queued);
        ASSERT_EQ(stream.FlushZone([&](auto bytes) {
            return live.ProcessRawInboundPacketForTesting(kClient, bytes.data(), bytes.size()) ==
                   ServerPacketNormalizationStatus::Success;
        }), 1u);
        const auto intake = live.GetLastMovementIntakeResultForTesting();
        ASSERT_TRUE(intake && intake->movementResult);
        ASSERT_EQ(intake->movementResult->decision, AuthoritativeMovementDecision::Queued);
        live.ForceTick(1.0 / config.tickRateHz);
        const auto position = live.GetControlledActorPositionForTesting(kEntity);
        ASSERT_TRUE(position);
        positions.push_back(*position);
        eventCounts.push_back(original.accepted.size());
        ASSERT_TRUE(stream.ReceiveZoneAck(ZoneInputFrames::Acknowledge(tick, tick)));
    }
    ASSERT_EQ(original.accepted.size(), 120u);
    for (std::size_t i = 0; i < original.accepted.size(); ++i)
    {
        EXPECT_EQ(original.accepted[i].inputSequence, i + 1);
        EXPECT_EQ(original.accepted[i].buttonMask, (i + 1) % 7 == 0 ? kButtonInteract : 0u);
    }
    ASSERT_EQ(original.accepted[6].buttonMask, kButtonInteract);
    EXPECT_GT(positions.back().x, 1.f);
    capture.Stop();
    InputReplay replay;
    ASSERT_EQ(replay.Decode(capture.Encode(), stream, 60), ReplayResult::Ok);
    ASSERT_EQ(replay.Play(stream, 60), ReplayResult::Ok);
    for (size_t i = 0; i < positions.size(); ++i)
    {
        const auto cmd = replay.Next();
        ASSERT_TRUE(cmd);
        const auto bytes = ZoneInputFrames::Encode(*cmd);
        ASSERT_EQ(playback.ProcessRawInboundPacketForTesting(kClient, bytes.data(), bytes.size()),
                  ServerPacketNormalizationStatus::Success);
        const auto intake = playback.GetLastMovementIntakeResultForTesting();
        ASSERT_TRUE(intake && intake->movementResult);
        ASSERT_EQ(intake->movementResult->decision, AuthoritativeMovementDecision::Queued);
        playback.ForceTick(1.0 / config.tickRateHz);
        ASSERT_EQ(repeated.accepted.size(), eventCounts[i]) << i;
        const auto position = playback.GetControlledActorPositionForTesting(kEntity);
        ASSERT_TRUE(position);
        EXPECT_EQ(position->x, positions[i].x);
        EXPECT_EQ(position->y, positions[i].y);
        EXPECT_EQ(position->z, positions[i].z);
    }
    for (size_t i = 0; i < original.accepted.size(); ++i)
    {
        const auto& step = original.accepted[i];
        const auto& actual = repeated.accepted[i];
        EXPECT_EQ(actual.serverTick, step.serverTick);
        EXPECT_EQ(actual.validatorDecision, step.validatorDecision);
        EXPECT_EQ(actual.inputSequence, step.inputSequence);
        EXPECT_EQ(actual.buttonMask, step.buttonMask);
        EXPECT_EQ(actual.lookYaw, step.lookYaw);
        EXPECT_EQ(actual.finalPosition.x, step.finalPosition.x);
        EXPECT_EQ(actual.finalPosition.y, step.finalPosition.y);
        EXPECT_EQ(actual.finalPosition.z, step.finalPosition.z);
    }
    EXPECT_EQ(replay.Mode(), ReplayMode::Finished);
    live.RemoveListener(&original);
    playback.RemoveListener(&repeated);
    EXPECT_EQ(live.GetPendingMovementDirtyReplicationIntentCountForTesting(),
              playback.GetPendingMovementDirtyReplicationIntentCountForTesting());
}

TEST(ZoneServerMovementAuthorityTests, RejectsDisallowedActionsAndOversizedLookBeforeQueuing)
{
    using namespace SagaEngine::Input;
    auto config = TestConfig();
    config.allowedInputButtons = kButtonJump;
    ZoneServer server(config);
    ASSERT_EQ(server.RegisterControlledActor(kClient, kEntity, {}), ActorOwnershipResult::Registered);
    const auto reject = [&](InputCommand command) {
        const auto bytes = ZoneInputFrames::Encode(command);
        EXPECT_EQ(server.ProcessRawInboundPacketForTesting(kClient, bytes.data(), bytes.size()),
                  ServerPacketNormalizationStatus::Success);
        const auto intake = server.GetLastMovementIntakeResultForTesting();
        ASSERT_TRUE(intake && intake->movementResult);
        EXPECT_EQ(intake->movementResult->decision, AuthoritativeMovementDecision::RejectInput);
    };
    auto command = NetworkCommand(1, 0.5f, 0.f);
    command.buttons = kButtonInteract;
    reject(command);
    command.buttons = kButtonJump;
    command.lookX = INT32_MIN;
    reject(command);
    command.lookX = 0;
    command.moveX = FixedFromFloat(1.f);
    command.moveY = FixedFromFloat(1.f);
    reject(command);
    EXPECT_TRUE(server.TickMovementForTesting(1, 1.0).results.empty());
    EXPECT_EQ(server.GetPendingMovementDirtyReplicationIntentCountForTesting(), 0u);
}

TEST(ZoneServerMovementAuthorityTests, BurstCannotMultiplyDistanceInOneStep)
{
    ZoneServer server(TestConfig());
    ASSERT_EQ(server.RegisterControlledActor(kClient, kEntity, {}), ActorOwnershipResult::Registered);
    for (uint32_t seq = 1; seq <= 3; ++seq)
    {
        const auto bytes = SagaEngine::Input::ZoneInputFrames::Encode(NetworkCommand(seq, 1.f, 0.f));
        ASSERT_EQ(server.ProcessRawInboundPacketForTesting(kClient, bytes.data(), bytes.size()),
                  ServerPacketNormalizationStatus::Success);
    }
    const auto report = server.TickMovementForTesting(1, 1.0);
    ASSERT_EQ(report.results.size(), 1u);
    ExpectPosition(report.results.front().finalPosition, 6.f, 0.f, 0.f);
}

static void ExerciseZoneInputConnection(bool bound, bool motion = false)
{
    using namespace SagaEngine::Input;
    using namespace SagaEngine::Networking;
    using namespace std::chrono_literals;
    auto config = TestConfig();
    config.ioThreadCount = 1;
    config.requireInputBinding = bound;
    config.sendMovementState = motion;
    ZoneServer server(config);
    ASSERT_TRUE(server.Initialize());
    asio::io_context context;
    asio::ip::tcp::socket client(context);
    std::thread worker([&] { server.Run(); });
    struct Stop
    {
        ZoneServer& server;
        std::thread& worker;
        ~Stop() { server.RequestShutdown(); worker.join(); }
    } stop{server, worker};

    // Keep the socket alive until the tick and I/O threads have both stopped.
    client.connect({asio::ip::address_v4::loopback(), server.GetBoundPort()});
    const auto deadline = std::chrono::steady_clock::now() + 5s;
    auto receive = [&](std::vector<uint8_t>& bytes) {
        const auto read = [&](size_t offset, size_t length) {
            while (client.available() < length)
            {
                if (std::chrono::steady_clock::now() >= deadline) return false;
                std::this_thread::sleep_for(1ms);
            }
            return asio::read(client, asio::buffer(bytes.data() + offset, length)) == length;
        };
        bytes.resize(PACKET_HEADER_SIZE);
        if (!read(0, PACKET_HEADER_SIZE)) return false;
        constexpr auto field = offsetof(PacketHeader, payloadSize);
        const size_t size = (size_t(bytes[field]) << 8) | bytes[field + 1];
        if (size > MAX_PAYLOAD_SIZE) return false;
        bytes.resize(PACKET_HEADER_SIZE + size);
        return read(PACKET_HEADER_SIZE, size);
    };
    std::vector<uint8_t> bytes;
    ASSERT_TRUE(receive(bytes));
    Packet challenge;
    ASSERT_TRUE(Packet::Deserialize(bytes.data(), bytes.size(), challenge));
    ASSERT_EQ(challenge.GetType(), PacketType::HandshakeRequest);
    size_t offset = 0;
    uint32_t version = 0;
    ClientId id = 0;
    ASSERT_TRUE(challenge.Read(version, offset));
    ASSERT_TRUE(challenge.Read(id, offset));
    ASSERT_EQ(server.RegisterControlledActor(id, kEntity, {}), ActorOwnershipResult::Registered);
    std::vector<uint8_t> response(sizeof(version));
    std::memcpy(response.data(), &version, sizeof(version));
    asio::write(client, asio::buffer(MakeFrame(PacketType::HandshakeResponse, response)));

    InputActionSet actions;
    ASSERT_TRUE(actions.BindAxis("Move", ActionValueType::Axis2D,
        *ParseAxisBinding(ActionValueType::Axis2D, "Keyboard", "D", "PositiveX")));
    InputCommandStream stream;
    ASSERT_TRUE(stream.Configure(actions, {"Move", "", {}}));
    const auto receiveBinding = [&] {
        while (std::chrono::steady_clock::now() < deadline)
        {
            if (!receive(bytes)) return false;
            Packet packet;
            if (!Packet::Deserialize(bytes.data(), bytes.size(), packet)) return false;
            if (packet.GetType() == PacketType::InputBinding) return stream.ReceiveZoneBinding(packet);
        }
        return false;
    };
    if (bound) ASSERT_TRUE(receiveBinding());
    RawInputFrame raw;
    raw.keys = {{KeyCode::D, true}};
    actions.Advance(raw);
    stream.Sample(actions);
    const auto target = static_cast<uint32_t>(server.GetStats().totalTicksProcessed.load() + 2);
    ASSERT_EQ(stream.QueueTick(target, 100), QueueInputResult::Queued);
    if (motion)
    {
        // A bad spawn estimate and a second command already in flight. The
        // first TCP correction must preserve that command without resending it.
        SagaEngine::ServerAuthority::Simulation::MovementPrediction prediction({}, 1.f / config.tickRateHz);
        prediction.Reset(stream.ZoneGeneration(), {10, 0, 0});
        ASSERT_EQ(stream.QueueTick(target + 1, 200), QueueInputResult::Queued);
        prediction.Predict(stream);
        EXPECT_NEAR(prediction.Current().position.x, 10.f + 12.f / config.tickRateHz, 1e-5f);
        ASSERT_EQ(stream.FlushZone([&](auto frame) {
            return asio::write(client, asio::buffer(frame.data(), frame.size())) == frame.size();
        }), 2u);
        for (uint32_t n = 1; n <= 2; ++n)
        {
            Packet packet;
            do
            {
                ASSERT_TRUE(receive(bytes));
                ASSERT_TRUE(Packet::Deserialize(bytes.data(), bytes.size(), packet));
            } while (packet.GetType() != PacketType::InputAck);
            ASSERT_TRUE(prediction.Reconcile(stream, packet));
            EXPECT_EQ(prediction.Confirmed(), n);
            EXPECT_EQ(prediction.Corrections(), 1u);
            EXPECT_EQ(prediction.Replayed(), 1u);
            EXPECT_NEAR(prediction.Current().position.x, 12.f / config.tickRateHz, 1e-5f);
        }
        const auto actual = server.GetControlledActorPositionForTesting(kEntity);
        ASSERT_TRUE(actual);
        EXPECT_FLOAT_EQ(actual->x, prediction.Current().position.x);
        EXPECT_EQ(stream.History().GetUnackedCount(), 0u);
        return;
    }
    ASSERT_EQ(stream.FlushZone([&](auto frame) {
        return asio::write(client, asio::buffer(frame.data(), frame.size())) == frame.size();
    }), 1u);
    while (stream.LastAck() == 0 && std::chrono::steady_clock::now() < deadline)
    {
        ASSERT_TRUE(receive(bytes));
        if (stream.ReceiveZoneAck(bytes)) break;
    }
    EXPECT_EQ(stream.LastAck(), 1u);
    EXPECT_GE(stream.LastServerTick(), target);
    EXPECT_EQ(stream.History().GetUnackedCount(), 0u);
    const auto position = server.GetControlledActorPositionForTesting(kEntity);
    ASSERT_TRUE(position.has_value());
    EXPECT_NEAR(position->x, 6.f / config.tickRateHz, 1e-5f);
    if (!bound) return;

    const auto old = stream.ZoneGeneration();
    ASSERT_NE(old, 0u);
    ASSERT_EQ(server.UnregisterControlledActor(id), ActorOwnershipResult::Unregistered);
    ASSERT_EQ(server.RegisterControlledActor(id, kEntity + 1, {}), ActorOwnershipResult::Registered);
    ASSERT_TRUE(receiveBinding());
    ASSERT_GT(stream.ZoneGeneration(), old);
    const auto next = static_cast<uint32_t>(server.GetStats().totalTicksProcessed.load() + 2);
    // Deliver two old intents before the legitimate command with the very same sequence.
    // Either being queued would consume its slot and move the new actor backwards.
    const auto stale = NetworkCommand(2, -1.f, 0.f, next);
    asio::write(client, asio::buffer(ZoneInputFrames::EncodeBound(stale, old)));
    asio::write(client, asio::buffer(ZoneInputFrames::Encode(stale)));
    stream.Sample(actions);
    ASSERT_EQ(stream.QueueTick(next, 200), QueueInputResult::Queued);
    ASSERT_EQ(stream.FlushZone([&](auto frame) {
        return asio::write(client, asio::buffer(frame.data(), frame.size())) == frame.size();
    }), 1u);
    while (stream.LastAck() != 2 && std::chrono::steady_clock::now() < deadline)
    {
        ASSERT_TRUE(receive(bytes));
        if (stream.ReceiveZoneAck(bytes)) break;
    }
    ASSERT_EQ(stream.LastAck(), 2u);
    const auto after = server.GetControlledActorPositionForTesting(kEntity + 1);
    ASSERT_TRUE(after);
    EXPECT_NEAR(after->x, 6.f / config.tickRateHz, 1e-5f);
}

TEST(ZoneServerMovementAuthorityTests, TcpLoopbackAcknowledgesProcessedInputOnTheOwningConnection)
{
    ExerciseZoneInputConnection(false);
}

TEST(ZoneServerMovementAuthorityTests, TcpMotionAckCorrectsSpawnAndReplaysOutstandingMovement)
{
    ExerciseZoneInputConnection(true, true);
}

TEST(ZoneServerMovementAuthorityTests, TcpHandoffRejectsDelayedAndUntaggedInputBeforeValidCommand)
{
    EXPECT_TRUE(ZoneServerConfig{}.requireInputBinding);
    ExerciseZoneInputConnection(true);
}

TEST(ZoneServerMovementAuthorityTests, ConfiguredResponseIntegratesNetworkCommandsAtTheZoneRate)
{
    using SagaEngine::ServerAuthority::Simulation::MovementResponse;
    auto config = TestConfig();
    config.tickRateHz = 60;
    config.movementResponse = MovementResponse::AccelerationLimited;
    config.movementAcceleration = 30.f;
    ZoneServer server(config);
    ASSERT_TRUE(server.Initialize());
    ASSERT_EQ(server.RegisterControlledActor(kClient, kEntity, {}), ActorOwnershipResult::Registered);
    float previous = 0;
    for (unsigned tick = 1; tick <= 24; ++tick)
    {
        const auto command = NetworkCommand(tick, tick <= 12 ? 1.f : 0.f, 0.f, tick);
        const auto frame = MakeFrame(PacketType::InputCommand, SerializeCommand(command));
        ASSERT_EQ(server.ProcessRawInboundPacketForTesting(kClient, frame.data(), frame.size()),
                  ServerPacketNormalizationStatus::Success);
        const auto intake = server.GetLastMovementIntakeResultForTesting();
        ASSERT_TRUE(intake && intake->movementResult);
        ASSERT_EQ(intake->movementResult->decision, AuthoritativeMovementDecision::Queued);
        server.ForceTick(1. / config.tickRateHz);
        const auto position = server.GetControlledActorPositionForTesting(kEntity);
        ASSERT_TRUE(position);
        const float velocity = (position->x - previous) * config.tickRateHz;
        previous = position->x;
        EXPECT_NEAR(velocity, .5f * (tick <= 12 ? tick : 24 - tick), .0001f);
    }
    EXPECT_NEAR(server.GetControlledActorPositionForTesting(kEntity)->x, 1.2f, .00001f);
}

TEST(ZoneServerMovementAuthorityTests, ReleasingControlRetiresInputUntilDisconnectEvenAcrossRespawns)
{
    using SagaEngine::ServerAuthority::Simulation::InputSession;
    ZoneServer server(TestConfig());
    const auto send = [&](std::uint32_t sequence, std::uint32_t tick,
                          AuthoritativeMovementDecision expected)
    {
        auto command = NetworkCommand(sequence, 1.f, 0.f, tick);
        command.buttons = SagaEngine::Input::kButtonInteract;
        command.flags |= SagaEngine::Input::kRequestInputAck;
        const auto frame = MakeFrame(PacketType::InputCommand, SerializeCommand(command));
        ASSERT_EQ(server.ProcessRawInboundPacketForTesting(kClient, frame.data(), frame.size()),
                  ServerPacketNormalizationStatus::Success);
        const auto intake = server.GetLastMovementIntakeResultForTesting();
        ASSERT_TRUE(intake && intake->movementResult);
        EXPECT_EQ(intake->movementResult->decision, expected);
    };
    ASSERT_EQ(server.RegisterControlledActor(kClient, kEntity, {}), ActorOwnershipResult::Registered);
    send(5, 1, AuthoritativeMovementDecision::Queued);
    send(8, 4, AuthoritativeMovementDecision::Queued);
    ASSERT_EQ(server.TickMovementForTesting(1, .25).results.size(), 1u);
    EXPECT_EQ(server.GetPendingMovementDirtyReplicationIntentCountForTesting(), 1u);
    ASSERT_EQ(server.UnregisterControlledActor(kClient), ActorOwnershipResult::Unregistered);
    EXPECT_EQ(server.GetPendingMovementDirtyReplicationIntentCountForTesting(), 0u);
    send(9, 2, AuthoritativeMovementDecision::RejectUnknownClient);

    ASSERT_EQ(server.RegisterControlledActor(kClient, kEntity + 1, {}), ActorOwnershipResult::Registered);
    send(7, 3, AuthoritativeMovementDecision::RejectQueue);
    send(8, 4, AuthoritativeMovementDecision::RejectQueue);
    EXPECT_TRUE(server.TickMovementForTesting(4, .25).results.empty());
    ASSERT_EQ(server.UnregisterControlledActor(kClient), ActorOwnershipResult::Unregistered);
    ASSERT_EQ(server.RegisterControlledActor(kClient, kEntity, {}), ActorOwnershipResult::Registered);
    send(5, 1, AuthoritativeMovementDecision::RejectQueue);
    send(9, 5, AuthoritativeMovementDecision::Queued);
    const auto next = server.TickMovementForTesting(5, .25);
    ASSERT_EQ(next.results.size(), 1u);
    EXPECT_EQ(next.results.front().inputSequence, 9u);
    EXPECT_TRUE(next.results.front().requestAck);

    ASSERT_EQ(server.UnregisterControlledActor(kClient), ActorOwnershipResult::Unregistered);
    EXPECT_EQ(server.UnregisterControlledActor(kClient, InputSession::End), ActorOwnershipResult::NotFound);
    ASSERT_EQ(server.RegisterControlledActor(kClient, kEntity, {}), ActorOwnershipResult::Registered);
    send(1, 6, AuthoritativeMovementDecision::Queued);
    ASSERT_EQ(server.TickMovementForTesting(6, .25).results.size(), 1u);
    EXPECT_EQ(server.UnregisterControlledActor(kClient, InputSession::End), ActorOwnershipResult::Unregistered);
    ASSERT_EQ(server.RegisterControlledActor(kClient, kEntity + 1, {}), ActorOwnershipResult::Registered);
    send(1, 7, AuthoritativeMovementDecision::Queued);
}

TEST(ZoneServerMovementAuthorityTests, NormalizedPacketObserverCannotRedirectInFlightInput)
{
    struct Observer final : IZoneServerListener
    {
        ZoneServer* server{};
        unsigned packets{};
        unsigned actions{};
        void OnInboundPacketNormalized(const NormalizedServerPacketView&) override
        {
            if (++packets != 1) return;
            EXPECT_EQ(server->UnregisterControlledActor(kClient), ActorOwnershipResult::Unregistered);
            EXPECT_EQ(server->RegisterControlledActor(kClient, kEntity + 1, {3, 0, 0}),
                      ActorOwnershipResult::Registered);
        }
        void OnPlayerInput(const SagaEngine::ServerAuthority::Simulation::AuthoritativeMovementResult& r) override
        {
            ++actions;
            EXPECT_EQ(r.entityId, kEntity + 1);
            EXPECT_EQ(r.inputSequence, 2u);
        }
    } observer;
    ZoneServer server(TestConfig());
    observer.server = &server;
    server.AddListener(&observer);
    ASSERT_EQ(server.RegisterControlledActor(kClient, kEntity, {}), ActorOwnershipResult::Registered);
    const auto send = [&](std::uint32_t sequence)
    {
        const auto frame = MakeFrame(PacketType::InputCommand, SerializeCommand(NetworkCommand(sequence, 1, 0)));
        ASSERT_EQ(server.ProcessRawInboundPacketForTesting(kClient, frame.data(), frame.size()),
                  ServerPacketNormalizationStatus::Success);
    };
    send(1);
    send(1);
    EXPECT_TRUE(server.TickMovementForTesting(1, .25).results.empty());
    EXPECT_EQ(observer.actions, 0u);
    const auto position = server.GetControlledActorPositionForTesting(kEntity + 1);
    ASSERT_TRUE(position);
    ExpectPosition(*position, 3, 0, 0);
    send(2);
    EXPECT_EQ(server.TickMovementForTesting(2, .25).results.size(), 1u);
    EXPECT_EQ(observer.actions, 1u);
    EXPECT_EQ(observer.packets, 3u);
}

TEST(ZoneServerMovementAuthorityTests, DiscardingOneDirtyActorPreservesOrderAndCoalescingForOthers)
{
    ZoneServer server(TestConfig());
    const auto move = [&](unsigned i, unsigned tick)
    {
        const auto frame = MakeFrame(PacketType::InputCommand, SerializeCommand(NetworkCommand(tick, 1, 0, tick)));
        ASSERT_EQ(server.ProcessRawInboundPacketForTesting(kClient + i, frame.data(), frame.size()),
                  ServerPacketNormalizationStatus::Success);
    };
    for (unsigned i = 0; i < 3; ++i)
    {
        ASSERT_EQ(server.RegisterControlledActor(kClient + i, kEntity + i, {}), ActorOwnershipResult::Registered);
        move(i, 1);
    }
    ASSERT_EQ(server.TickMovementForTesting(1, .25).results.size(), 3u);
    ASSERT_EQ(server.UnregisterControlledActor(kClient + 1), ActorOwnershipResult::Unregistered);
    ASSERT_EQ(server.RegisterControlledActor(kClient + 3, kEntity + 1, {}), ActorOwnershipResult::Registered);
    move(2, 2);
    move(3, 2);
    ASSERT_EQ(server.TickMovementForTesting(2, .25).results.size(), 2u);
    const auto intents = server.ConsumeMovementDirtyReplicationIntentsForTesting();
    ASSERT_EQ(intents.size(), 3u);
    EXPECT_EQ(intents[0].entityId, kEntity);
    EXPECT_EQ(intents[0].serverTick, 1u);
    EXPECT_EQ(intents[1].entityId, kEntity + 2);
    EXPECT_EQ(intents[1].serverTick, 2u);
    EXPECT_EQ(intents[2].entityId, kEntity + 1);
    EXPECT_EQ(intents[2].serverTick, 2u);
}
