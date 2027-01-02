// SPDX-License-Identifier: MPL-2.0
#include "SagaEngine/Input/Networking/InputCommandStream.h"
#include "SagaEngine/Input/Networking/ClientPrediction.h"
#include "SagaEngine/Input/Networking/InputPacketHandler.h"
#include "SagaEngine/Networking/ReliableChannel.h"

#include <gtest/gtest.h>

namespace
{
using namespace SagaEngine::Input;
using namespace SagaEngine::Networking;

class InputCommandStreamTests : public testing::Test
{
protected:
    InputActionSet actions;
    InputCommandStream stream;
    InputCommandLayout layout{"Move", "", {{"Jump", kButtonJump}, {"Run", kButtonSprint, CommandTrigger::Hold},
                                            {"Jump", kButtonInteract, CommandTrigger::Release}}};

    void SetUp() override
    {
        ASSERT_TRUE(actions.Bind("Jump", KeyCode::Space));
        ASSERT_TRUE(actions.Bind("Run", KeyCode::R));
        ASSERT_TRUE(actions.BindAxis("Move", ActionValueType::Axis2D,
            *ParseAxisBinding(ActionValueType::Axis2D, "Keyboard", "D", "PositiveX")));
        ASSERT_TRUE(actions.BindAxis("Move", ActionValueType::Axis2D,
            *ParseAxisBinding(ActionValueType::Axis2D, "Keyboard", "W", "PositiveY")));
        ASSERT_TRUE(stream.Configure(actions, layout));
    }

    void Poll(const RawInputFrame& raw)
    {
        actions.Advance(raw);
        stream.Sample(actions);
    }
};

TEST_F(InputCommandStreamTests, RejectsUnknownOrAmbiguousLayoutsWithoutReplacingTheWorkingMap)
{
    EXPECT_FALSE(stream.Configure(actions, {}));
    EXPECT_FALSE(stream.Configure(actions, {"Jump", "", {}}));
    EXPECT_FALSE(stream.Configure(actions, {"Move", "Missing", {}}));
    EXPECT_FALSE(stream.Configure(actions, {"", "", {{"Move", kButtonJump}}}));
    EXPECT_FALSE(stream.Configure(actions, {"", "", {{"Jump", 0}}}));
    EXPECT_FALSE(stream.Configure(actions, {"", "", {{"Jump", 3}}}));
    EXPECT_FALSE(stream.Configure(actions, {"", "", {{"Jump", 1}, {"Run", 1}}}));
    ASSERT_EQ(stream.QueueTick(0, 42), QueueInputResult::Queued);
    EXPECT_FALSE(stream.Configure(actions, layout));
    EXPECT_EQ(stream.QueueTick(0, 43), QueueInputResult::StaleTick);
    EXPECT_EQ(stream.History().GetPendingCount(), 1u);
}

TEST(InputCommandLayoutTests, DigitalMovementCancelsOppositesAndNormalizesDiagonals)
{
    InputActionSet actions;
    ASSERT_TRUE(actions.Bind("Left", KeyCode::A));
    ASSERT_TRUE(actions.Bind("Right", KeyCode::D));
    ASSERT_TRUE(actions.Bind("Back", KeyCode::S));
    ASSERT_TRUE(actions.Bind("Forward", KeyCode::W));
    ASSERT_TRUE(actions.BindAxis("Stick", ActionValueType::Axis2D,
        *ParseAxisBinding(ActionValueType::Axis2D, "Keyboard", "E", "PositiveX")));
    InputCommandStream stream;
    InputCommandLayout layout;
    layout.digitalMove = DigitalMoveBinding{"Left", "Right", "Back", "Forward"};
    ASSERT_TRUE(stream.Configure(actions, layout));
    for (auto invalid : {"", "Unknown", "Left", "Stick"})
    {
        auto bad = layout;
        bad.digitalMove->forward = invalid;
        EXPECT_FALSE(stream.Configure(actions, bad));
    }
    layout.move = "Stick";
    EXPECT_FALSE(stream.Configure(actions, layout));
    for (unsigned keys = 0; keys < 16; ++keys)
    {
        RawInputFrame raw;
        raw.keys = {{KeyCode::A, bool(keys & 1)}, {KeyCode::D, bool(keys & 2)},
                    {KeyCode::S, bool(keys & 4)}, {KeyCode::W, bool(keys & 8)}};
        actions.Advance(raw);
        stream.Sample(actions);
        ASSERT_EQ(stream.QueueTick(keys + 1, 0), QueueInputResult::Queued);
        const auto command = stream.History().FindByTick(keys + 1);
        ASSERT_TRUE(command);
        const int x = int(bool(keys & 2)) - int(bool(keys & 1));
        const int y = int(bool(keys & 8)) - int(bool(keys & 4));
        const float unit = x && y ? 0.70710678f : 1.f;
        EXPECT_NEAR(FloatFromFixed(command->moveX), x * unit, 0.00002f);
        EXPECT_NEAR(FloatFromFixed(command->moveY), y * unit, 0.00002f);
    }
}

TEST_F(InputCommandStreamTests, ShortPressSurvivesEmptyPollAndHoldSurvivesCatchUp)
{
    RawInputFrame raw;
    raw.keys = {{KeyCode::Space, true}, {KeyCode::Space, false}, {KeyCode::R, true},
                {KeyCode::D, true}, {KeyCode::W, true}};
    Poll(raw);
    Poll({});
    ASSERT_EQ(stream.QueueTick(50, 100), QueueInputResult::Queued);
    ASSERT_EQ(stream.QueueTick(51, 110), QueueInputResult::Queued);
    const auto pending = stream.History().PeekPending();
    ASSERT_EQ(pending.size(), 2u);
    EXPECT_EQ(+pending[0].buttons, kButtonJump | kButtonInteract | kButtonSprint);
    EXPECT_EQ(+pending[1].buttons, kButtonSprint);
    EXPECT_EQ(+pending[1].moveX, +pending[1].moveY);
    EXPECT_NEAR(FloatFromFixed(pending[1].moveX), 0.7071f, 0.0001f);
    EXPECT_EQ(pending[1].flags, kRequestInputAck);
    stream.CancelInput();
    ASSERT_EQ(stream.QueueTick(52, 120), QueueInputResult::Queued);
    auto neutral = stream.History().FindByTick(52);
    ASSERT_TRUE(neutral.has_value());
    EXPECT_EQ(+neutral->buttons, 0u);
    EXPECT_EQ(+neutral->moveX, 0);
}

TEST_F(InputCommandStreamTests, TwoTapsRemainDistinctAcrossPollBoundaries)
{
    RawInputFrame raw;
    raw.keys = {{KeyCode::Space, true}, {KeyCode::Space, false},
                {KeyCode::Space, true}, {KeyCode::Space, false}};
    Poll(raw);
    for (uint32_t tick = 1; tick <= 3; ++tick)
        ASSERT_EQ(stream.QueueTick(tick, tick), QueueInputResult::Queued);
    const auto pending = stream.History().PeekPending();
    ASSERT_EQ(pending.size(), 3u);
    EXPECT_TRUE(HasButton(pending[0], kButtonJump));
    EXPECT_TRUE(HasButton(pending[1], kButtonJump));
    EXPECT_TRUE(HasButton(pending[0], kButtonInteract));
    EXPECT_TRUE(HasButton(pending[1], kButtonInteract));
    EXPECT_EQ(+pending[2].buttons, 0u);
}

TEST_F(InputCommandStreamTests, RevocationClearsHeldStateWithoutSendingReleaseCommands)
{
    ASSERT_TRUE(actions.Bind("Jump", GamepadButton::South));
    ASSERT_TRUE(actions.BindInteraction("Long", InteractionType::Hold, {"Jump"}, 10));
    ASSERT_TRUE(stream.Configure(actions, {"", "", {{"Jump", 1, CommandTrigger::Release},
                                                    {"Long", 2, CommandTrigger::Release}}}));
    for (bool pad : {false, true})
    {
        RawInputFrame raw;
        const auto time = pad ? 50000u : 1000u;
        raw.frameTimestampUs = time + 12000;
        if (pad) raw.gamepadButtons = {{7, GamepadButton::South, true, time}};
        else raw.keys = {{KeyCode::Space, true, false, {}, time}};
        Poll(raw);
        ASSERT_TRUE(actions.Held().contains("Long"));
        raw.Clear();
        if (pad) raw.gamepadConnections = {{7, false, time + 13000}};
        else raw.keys = {{KeyCode::Space, false, false, {}, time + 13000, true}};
        Poll(raw);
        EXPECT_TRUE(actions.Held().empty());
        EXPECT_TRUE(actions.Released().contains("Jump"));
        EXPECT_TRUE(actions.ReleaseEdges().empty());
        ASSERT_EQ(stream.QueueTick(time, time), QueueInputResult::Queued);
        EXPECT_EQ(+stream.History().PeekPending().back().buttons, 0u);
    }
}

TEST_F(InputCommandStreamTests, OnlyAcknowledgeSentSequencesAndRetryTheSameBytes)
{
    ASSERT_EQ(stream.QueueTick(11, 100), QueueInputResult::Queued);
    ASSERT_EQ(stream.QueueTick(12, 200), QueueInputResult::Queued);
    std::vector<uint8_t> failed;
    EXPECT_EQ(stream.FlushZone([&](auto frame) {
        if (failed.empty()) { failed.push_back(0); return true; }
        failed.assign(frame.begin(), frame.end());
        return false;
    }), 1u);
    EXPECT_EQ(stream.History().GetPendingCount(), 1u);
    EXPECT_FALSE(stream.ReceiveZoneAck(ZoneInputFrames::Acknowledge(2, 12)));
    auto malformed = ZoneInputFrames::Acknowledge(1, 11);
    malformed[0] ^= 0xff;
    EXPECT_FALSE(stream.ReceiveZoneAck(malformed));
    auto damaged = ZoneInputFrames::Acknowledge(1, 11);
    damaged.back() ^= 1;
    EXPECT_FALSE(stream.ReceiveZoneAck(damaged));
    auto extra = ZoneInputFrames::Acknowledge(1, 11);
    extra.push_back(0);
    EXPECT_FALSE(stream.ReceiveZoneAck(extra));
    EXPECT_FALSE(stream.ReceiveZoneAck(std::span(failed).first(7)));
    EXPECT_FALSE(stream.ReceiveZoneAck(failed));
    EXPECT_TRUE(stream.ReceiveZoneAck(ZoneInputFrames::Acknowledge(1, 11)));
    EXPECT_FALSE(stream.ReceiveZoneAck(ZoneInputFrames::Acknowledge(1, 11)));
    EXPECT_EQ(stream.FlushZone([&](auto frame) {
        EXPECT_EQ(std::vector<uint8_t>(frame.begin(), frame.end()), failed);
        return true;
    }), 1u);
    EXPECT_FALSE(stream.ReceiveZoneAck(ZoneInputFrames::Acknowledge(2, 10)));
    EXPECT_EQ(stream.History().GetUnackedCount(), 1u);
    EXPECT_TRUE(stream.ReceiveZoneAck(ZoneInputFrames::Acknowledge(2, 12)));
    EXPECT_EQ(stream.History().GetUnackedCount(), 0u);
    stream.Reset();
    EXPECT_EQ(stream.LastAck(), 0u);
    ASSERT_EQ(stream.QueueTick(1, 0), QueueInputResult::Queued);
    EXPECT_EQ(+stream.History().PeekPending().front().sequence, 1u);
}

TEST_F(InputCommandStreamTests, BackpressureDoesNotLoseAPressOrAdvanceSequence)
{
    for (uint32_t n = 1; n <= kMaxUnackedCommands; ++n)
        ASSERT_EQ(stream.QueueTick(n, n), QueueInputResult::Queued);
    ASSERT_EQ(stream.Flush([](const auto&) { return true; }), kMaxUnackedCommands);
    RawInputFrame raw;
    raw.keys = {{KeyCode::Space, true}, {KeyCode::Space, false}};
    Poll(raw);
    EXPECT_EQ(stream.QueueTick(300, 500), QueueInputResult::Full);
    EXPECT_TRUE(stream.ReceiveZoneAck(ZoneInputFrames::Acknowledge(100, 300)));
    ASSERT_EQ(stream.QueueTick(301, 600), QueueInputResult::Queued);
    const auto pending = stream.History().PeekPending();
    ASSERT_EQ(pending.size(), 1u);
    EXPECT_TRUE(HasButton(pending.front(), kButtonJump));
    EXPECT_EQ(+pending.front().sequence, kMaxUnackedCommands + 1);
}

TEST_F(InputCommandStreamTests, ReliableLoopbackRetiresMoreThanOneHistoryWindow)
{
    ServerInputProcessor processor;
    processor.AddClient(1);
    InputPacketHandler handler(processor);
    ReliableChannel client(1), server(2);
    ASSERT_TRUE(client.Initialize({}));
    ASSERT_TRUE(server.Initialize({}));
    client.SetConnected(true);
    server.SetConnected(true);
    const auto transfer = [](ReliableChannel& from, ReliableChannel& to) {
        for (const auto& packet : from.GetPacketsToSend())
        {
            const auto bytes = packet.GetSerializedData();
            to.Receive(bytes.data(), bytes.size());
        }
    };
    for (uint32_t tick = 1; tick <= 300; ++tick)
    {
        client.Update(tick * 16);
        server.Update(tick * 16);
        RawInputFrame raw;
        if (tick == 300) raw.keys = {{KeyCode::Space, true}, {KeyCode::Space, false}};
        Poll(raw);
        ASSERT_EQ(stream.QueueTick(tick, tick * 16000), QueueInputResult::Queued);
        ASSERT_EQ(stream.Flush([&](const InputCommand& command) {
            Packet packet(PacketType::InputCommand);
            const auto bytes = InputCommandSerializer::Serialize(command);
            return packet.WriteBytes(bytes.data(), bytes.size()) && client.Send(std::move(packet));
        }), 1u);
        transfer(client, server);
        for (const auto& packet : server.GetReceivedPackets()) handler.OnPacketReceived(1, packet);
        const auto result = processor.ProcessTick(tick);
        ASSERT_EQ(result.entries.size(), 1u);
        ASSERT_TRUE(result.entries.front().hasCommand);
        ASSERT_FALSE(result.entries.front().wasInvalid);
        EXPECT_EQ(HasButton(result.entries.front().command, kButtonJump), tick == 300);
        for (auto& ack : handler.BuildAckPackets(result.acks, tick)) ASSERT_TRUE(server.Send(std::move(ack.packet)));
        transfer(server, client);
        for (const auto& packet : client.GetReceivedPackets()) ASSERT_TRUE(stream.ReceiveAck(packet));
        ASSERT_EQ(stream.LastAck(), tick);
        EXPECT_EQ(stream.History().GetUnackedCount(), 0u);
    }
    const auto gap = processor.ProcessTick(301);
    ASSERT_EQ(gap.entries.size(), 1u);
    EXPECT_FALSE(gap.entries.front().hasCommand);
    EXPECT_TRUE(gap.acks.empty());
}

TEST_F(InputCommandStreamTests, PacketHandlerRejectsTrailingBytes)
{
    ServerInputProcessor processor;
    processor.AddClient(1);
    InputPacketHandler handler(processor);
    Packet packet(PacketType::InputCommand);
    const auto data = InputCommandSerializer::Serialize(MakeInputCommand(1, 1, 1));
    ASSERT_TRUE(packet.WriteBytes(data.data(), data.size()));
    ASSERT_TRUE(packet.Write(uint8_t{0}));
    handler.OnPacketReceived(1, packet);
    EXPECT_EQ(handler.GetTotalPacketsRejected(), 1u);
    EXPECT_EQ(processor.GetInbox(1)->GetQueueDepth(), 0u);
}

TEST_F(InputCommandStreamTests, BindingChangeClearsOldSamplesRetriesAndUnackedHistory)
{
    const auto bind = [&](uint64_t generation) {
        const auto bytes = ZoneInputFrames::Binding(generation);
        Packet packet;
        return Packet::Deserialize(bytes.data(), bytes.size(), packet) && stream.ReceiveZoneBinding(packet);
    };
    constexpr uint64_t first = 0x0102030405060708ULL;
    EXPECT_FALSE(bind(0));
    ASSERT_TRUE(bind(first));
    RawInputFrame raw;
    raw.keys = {{KeyCode::Space, true}, {KeyCode::D, true}, {KeyCode::R, true}};
    Poll(raw);
    ASSERT_EQ(stream.QueueTick(1, 10), QueueInputResult::Queued);
    ASSERT_EQ(stream.FlushZone([](auto) { return true; }), 1u);
    ASSERT_EQ(stream.QueueTick(2, 20), QueueInputResult::Queued);
    ASSERT_EQ(stream.FlushZone([](auto) { return false; }), 0u);
    EXPECT_FALSE(bind(first - 1));
    ASSERT_TRUE(bind(first));
    EXPECT_EQ(stream.History().GetUnackedCount(), 1u);
    EXPECT_EQ(stream.History().GetPendingCount(), 1u);

    ASSERT_TRUE(bind(first + 1));
    EXPECT_EQ(stream.History().GetUnackedCount(), 0u);
    EXPECT_EQ(stream.History().GetPendingCount(), 0u);
    EXPECT_EQ(stream.QueueTick(2, 20), QueueInputResult::StaleTick);
    ASSERT_EQ(stream.QueueTick(3, 30), QueueInputResult::Queued);
    const auto check = [](std::span<const uint8_t> frame) {
        if (frame.size() != ZoneInputFrames::BoundCommand{}.size()) return false;
        InputCommand command{};
        uint64_t generation = 0;
        if (!ZoneInputFrames::Decode(frame.subspan(kServerPacketFrameHeaderSize), command, generation))
            return false;
        return generation == first + 1 && command.sequence == 3 && command.buttons == 0 &&
               command.moveX == 0 && command.moveY == 0;
    };
    ASSERT_EQ(stream.FlushZone(check), 1u);
    EXPECT_FALSE(stream.ReceiveZoneAck(ZoneInputFrames::Acknowledge(3, 4)));
    EXPECT_FALSE(stream.ReceiveZoneAck(ZoneInputFrames::Acknowledge(3, 4, first)));
    EXPECT_FALSE(stream.ReceiveZoneAck(ZoneInputFrames::Acknowledge(2, 4, first + 1)));
    EXPECT_EQ(stream.LastAck(), 0u);
    EXPECT_EQ(stream.History().GetUnackedCount(), 1u);
    ASSERT_TRUE(stream.ReceiveZoneAck(ZoneInputFrames::Acknowledge(3, 4, first + 1)));
    stream.Reset();
    EXPECT_EQ(stream.ZoneGeneration(), 0u);
    EXPECT_TRUE(bind(1));
}

TEST_F(InputCommandStreamTests, BoundWireFormatKeepsCommandBytesAndRejectsAmbiguousLengths)
{
    const auto command = MakeInputCommand(12, 34, 56);
    const auto original = InputCommandSerializer::Serialize(command);
    const auto frame = ZoneInputFrames::EncodeBound(command, 0x0102030405060708ULL);
    const auto payload = std::span<const uint8_t>(frame).subspan(kServerPacketFrameHeaderSize);
    ASSERT_EQ(payload.size(), 48u);
    EXPECT_EQ(frame[4], 48u);
    EXPECT_TRUE(std::equal(original.begin(), original.end(), payload.begin()));
    for (size_t n = 0; n < 8; ++n) EXPECT_EQ(payload[40 + n], 8 - n);
    InputCommand decoded{};
    uint64_t generation{};
    for (size_t n = 0; n <= payload.size(); ++n)
        EXPECT_EQ(ZoneInputFrames::Decode(payload.first(n), decoded, generation), n == 40 || n == 48);
    EXPECT_EQ(generation, 0x0102030405060708ULL);
    auto zero = ZoneInputFrames::EncodeBound(command, 0);
    EXPECT_FALSE(ZoneInputFrames::Decode(std::span<const uint8_t>(zero).subspan(kServerPacketFrameHeaderSize),
                                         decoded, generation));
    auto extra = std::vector<uint8_t>(payload.begin(), payload.end());
    extra.push_back(1);
    EXPECT_FALSE(ZoneInputFrames::Decode(extra, decoded, generation));
    Packet truncated(PacketType::InputBinding);
    truncated.Write(uint32_t{7});
    EXPECT_FALSE(stream.ReceiveZoneBinding(truncated));
    Packet wrong(PacketType::InputAck);
    wrong.Write(uint64_t{3});
    EXPECT_FALSE(stream.ReceiveZoneBinding(wrong));
    EXPECT_EQ(stream.ZoneGeneration(), 0u);
}

TEST_F(InputCommandStreamTests, NewBindingDuringSendCannotRetagTheRestOfTheBatch)
{
    const auto bind = [&](uint64_t generation) {
        const auto bytes = ZoneInputFrames::Binding(generation);
        Packet packet;
        return Packet::Deserialize(bytes.data(), bytes.size(), packet) && stream.ReceiveZoneBinding(packet);
    };
    ASSERT_TRUE(bind(1));
    ASSERT_EQ(stream.QueueTick(1, 10), QueueInputResult::Queued);
    ASSERT_EQ(stream.QueueTick(2, 20), QueueInputResult::Queued);
    unsigned sends = 0;
    const auto sent = stream.FlushZone([&](auto) {
        ++sends;
        return bind(2);
    });
    EXPECT_EQ(sent, 1u);
    EXPECT_EQ(sends, 1u);
    EXPECT_EQ(stream.ZoneGeneration(), 2u);
    EXPECT_FALSE(stream.ReceiveZoneAck(ZoneInputFrames::Acknowledge(1, 2, 2)));
    EXPECT_EQ(stream.History().GetUnackedCount(), 0u);
    ASSERT_EQ(stream.QueueTick(3, 30), QueueInputResult::Queued);
    ASSERT_EQ(stream.FlushZone([](auto) { return true; }), 1u);
    EXPECT_TRUE(stream.ReceiveZoneAck(ZoneInputFrames::Acknowledge(3, 3, 2)));
}

TEST(ClientPredictionTests, CorrectionReplacesAnchorAndReplaysEachLaterCommandOnce)
{
    int simulated = 0;
    ClientPrediction<int> client({[&](int x, const InputCommand&) { ++simulated; return x + 1; },
                                  std::equal_to<int>{}});
    const auto a = MakeInputCommand(1, 10, 100);
    const auto b = MakeInputCommand(2, 11, 110);
    client.ApplyLocalCommand(a, 0);
    client.ApplyLocalCommand(b, 1);
    const std::array pending{b};
    EXPECT_TRUE(client.Reconcile(10, 5, pending).corrected);
    EXPECT_EQ(client.GetSnapshotAt(10), 5);
    EXPECT_EQ(client.GetSnapshotAt(11), 6);
    EXPECT_EQ(client.GetPredictedState(), 6);
    EXPECT_FALSE(client.Reconcile(10, 5, pending).corrected);
    EXPECT_EQ(simulated, 3);
    EXPECT_EQ(client.GetLatestPredictedTick(), 11u);
    EXPECT_TRUE(client.Reconcile(11, 7, {}).corrected);
    EXPECT_FALSE(client.Reconcile(10, 5, pending).corrected);
    EXPECT_EQ(client.GetPredictedState(), 7);
    EXPECT_EQ(simulated, 3);
    client.Reset();
    EXPECT_EQ(client.GetLatestPredictedTick(), 0u);
    EXPECT_EQ(client.GetPredictedState(), 0);
    EXPECT_FALSE(client.GetSnapshotAt(11));
}

TEST(ClientPredictionTests, SparseTicksAndRingReuseCannotReviveRetiredHistory)
{
    ClientPrediction<int> client({[](int x, const InputCommand&) { return x + 1; },
                                  std::equal_to<int>{}});
    const auto a = MakeInputCommand(1, 100, 1);
    const auto b = MakeInputCommand(2, 356, 2);
    client.ApplyLocalCommand(a, 0);
    client.ApplyLocalCommand(b, 1);
    const std::array pending{b};
    EXPECT_TRUE(client.Reconcile(100, 5, pending).corrected);
    EXPECT_EQ(client.GetSnapshotAt(356), 6);
    EXPECT_FALSE(client.Reconcile(100, 5, pending).corrected);
    EXPECT_TRUE(client.Reconcile(400, 8, {}).corrected);
    EXPECT_EQ(client.GetLatestPredictedTick(), 400u);
    EXPECT_EQ(client.GetSnapshotAt(400), 8);
    EXPECT_EQ(client.GetPredictedState(), 8);
}
} // namespace
