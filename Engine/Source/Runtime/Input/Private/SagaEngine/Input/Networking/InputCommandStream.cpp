// SPDX-License-Identifier: MPL-2.0
#include "SagaEngine/Input/Networking/InputCommandStream.h"
#include "SagaEngine/Input/Diagnostics/InputDebugger.h"
#include "SagaEngine/Input/Networking/InputPacketHandler.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <limits>
#include <utility>

namespace SagaEngine::Input
{
namespace
{
void Write32(uint8_t* out, uint32_t value) noexcept
{
    for (unsigned i = 0; i < 4; ++i) out[i] = static_cast<uint8_t>(value >> (8 * i));
}

using GenerationBytes = std::array<uint8_t, sizeof(uint64_t)>;

GenerationBytes EncodeGeneration(uint64_t value) noexcept
{
    GenerationBytes bytes{};
    Write32(bytes.data(), static_cast<uint32_t>(value));
    Write32(bytes.data() + 4, static_cast<uint32_t>(value >> 32));
    return bytes;
}

uint64_t DecodeGeneration(const uint8_t* bytes) noexcept
{
    uint64_t value = 0;
    for (unsigned i = 0; i < sizeof(value); ++i)
        value |= uint64_t{bytes[i]} << (8 * i);
    return value;
}

template<size_t Size>
uint8_t* Header(std::array<uint8_t, Size>& frame, Networking::PacketType type) noexcept
{
    static_assert(Networking::kServerPacketFrameHeaderSize == 8);
    constexpr auto magic = Networking::kServerPacketFrameMagic;
    frame[0] = static_cast<uint8_t>(magic);
    frame[1] = static_cast<uint8_t>(magic >> 8);
    frame[2] = static_cast<uint8_t>(type);
    frame[3] = 0;
    Write32(frame.data() + 4, static_cast<uint32_t>(Size - 8));
    return frame.data() + 8;
}
}

ZoneInputFrames::Command ZoneInputFrames::Encode(const InputCommand& command) noexcept
{
    Command frame{};
    const auto bytes = InputCommandSerializer::Serialize(command);
    std::copy(bytes.begin(), bytes.end(), Header(frame, Networking::PacketType::InputCommand));
    return frame;
}

ZoneInputFrames::BoundCommand ZoneInputFrames::EncodeBound(
    const InputCommand& command, uint64_t generation) noexcept
{
    BoundCommand frame{};
    auto* payload = Header(frame, Networking::PacketType::InputCommand);
    const auto bytes = InputCommandSerializer::Serialize(command);
    const auto suffix = EncodeGeneration(generation);
    std::copy(bytes.begin(), bytes.end(), payload);
    std::copy(suffix.begin(), suffix.end(), payload + bytes.size());
    return frame;
}

bool ZoneInputFrames::Decode(std::span<const uint8_t> payload, InputCommand& command,
                             uint64_t& generation) noexcept
{
    constexpr auto size = InputCommandSerializer::kWireSize;
    if (payload.size() != size && payload.size() != size + sizeof(uint64_t)) return false;
    const bool bound = payload.size() != size;
    const uint64_t value = bound ? DecodeGeneration(payload.data() + size) : 0;
    if (bound && !value) return false;
    if (InputCommandSerializer::Deserialize(payload.first(size), command) !=
        InputCommandSerializer::DeserializeResult::Ok) return false;
    generation = value;
    return true;
}

std::vector<uint8_t> ZoneInputFrames::Binding(uint64_t generation)
{
    Networking::Packet packet(Networking::PacketType::InputBinding);
    packet.Write(EncodeGeneration(generation));
    return packet.GetSerializedData();
}

std::vector<uint8_t> ZoneInputFrames::Acknowledge(uint32_t sequence, uint32_t tick, uint64_t generation)
{
    auto packet = InputPacketHandler::MakeAck(sequence, tick);
    if (generation) packet.Write(EncodeGeneration(generation));
    return packet.GetSerializedData();
}

namespace
{
// Six little-endian IEEE-754 words appended to a generation-bound ACK.
using MotionBytes = std::array<uint8_t, 24>;
static_assert(sizeof(float) == 4 && std::numeric_limits<float>::is_iec559);
}

std::vector<uint8_t> ZoneInputFrames::AcknowledgeMotion(
    uint32_t sequence, uint32_t tick, uint64_t generation, const ZoneMotionState& state)
{
    if (!generation) return {};
    auto packet = InputPacketHandler::MakeAck(sequence, tick);
    MotionBytes bytes{};
    for (size_t i = 0; i < 3; ++i)
    {
        Write32(bytes.data() + 4 * i, std::bit_cast<uint32_t>(state.position[i]));
        Write32(bytes.data() + 12 + 4 * i, std::bit_cast<uint32_t>(state.velocity[i]));
    }
    packet.Write(EncodeGeneration(generation));
    packet.Write(bytes);
    return packet.GetSerializedData();
}

std::optional<ZoneMotionState> InputCommandStream::ReceiveMotionAck(const Networking::Packet& packet)
{
    if (!generation_ || !packet.IsValid() || packet.GetType() != Networking::PacketType::InputAck ||
        packet.GetPayloadSize() != sizeof(InputAckPayload) + sizeof(GenerationBytes) + sizeof(MotionBytes))
        return std::nullopt;

    InputAckPayload ack{};
    GenerationBytes binding{};
    MotionBytes bytes{};
    size_t offset = 0;
    if (!packet.Read(ack, offset) || !packet.Read(binding, offset) ||
        DecodeGeneration(binding.data()) != generation_ || !packet.Read(bytes, offset))
        return std::nullopt;

    const auto readFloat = [&](size_t index) {
        uint32_t word = 0;
        for (unsigned i = 0; i < 4; ++i)
            word |= uint32_t{bytes[index + i]} << (8 * i);
        return std::bit_cast<float>(word);
    };
    ZoneMotionState state;
    for (size_t i = 0; i < 3; ++i)
    {
        state.position[i] = readFloat(4 * i);
        state.velocity[i] = readFloat(12 + 4 * i);
        if (!std::isfinite(state.position[i]) || !std::isfinite(state.velocity[i])) return std::nullopt;
    }
    // Never retire history until the entire authoritative sample is valid.
    if (!Acknowledge(ack.lastProcessedSequence, ack.serverTick)) return std::nullopt;
    return state;
}

bool InputCommandStream::Configure(const InputActionSet& actions, InputCommandLayout layout)
{
    if (history_.GetPendingCount() || history_.GetUnackedCount()) return false;
    const auto validAxis = [&](const std::string& name) {
        return name.empty() || actions.ValueType(name) == ActionValueType::Axis2D;
    };
    if (!validAxis(layout.move) || !validAxis(layout.look) ||
        (layout.move.empty() && !layout.digitalMove && layout.look.empty() && layout.buttons.empty())) return false;
    if (layout.digitalMove)
    {
        if (!layout.move.empty()) return false;
        const auto& d = *layout.digitalMove;
        const std::array<std::string_view, 4> names{d.left, d.right, d.back, d.forward};
        for (size_t i = 0; i < names.size(); ++i)
        {
            if (names[i].empty() || actions.ValueType(names[i]) != ActionValueType::Button) return false;
            for (size_t j = 0; j < i; ++j)
                if (names[j] == names[i]) return false;
        }
    }
    uint32_t used = 0;
    for (const auto& binding : layout.buttons)
    {
        if (!std::has_single_bit(binding.bit) || (used & binding.bit) ||
            actions.ValueType(binding.action) != ActionValueType::Button ||
            (binding.trigger != CommandTrigger::Press && binding.trigger != CommandTrigger::Hold &&
             binding.trigger != CommandTrigger::Release)) return false;
        used |= binding.bit;
    }
    std::sort(layout.buttons.begin(), layout.buttons.end(),
              [](const auto& a, const auto& b) { return a.bit < b.bit; });
    layout_ = std::move(layout);
    CancelInput();
    configured_ = true;
    return true;
}

// FNV-1a over length-prefixed semantic names and the canonical button order.
// Physical keys and controller IDs deliberately do not participate.
uint64_t InputCommandStream::LayoutId() const noexcept
{
    if (!configured_) return 0;
    uint64_t hash = 14695981039346656037ull;
    const auto byte = [&](uint8_t value) { hash = (hash ^ value) * 1099511628211ull; };
    const auto word = [&](uint32_t value) {
        for (int i = 0; i < 4; ++i) byte(static_cast<uint8_t>(value >> (8 * i)));
    };
    const auto name = [&](const std::string& value) {
        word(static_cast<uint32_t>(value.size()));
        for (auto c : value) byte(static_cast<uint8_t>(c));
    };
    name(layout_.move);
    name(layout_.look);
    if (layout_.digitalMove)
    {
        // Zero is not a valid button bit. Existing axis layouts retain their IDs.
        word(0);
        const auto& d = *layout_.digitalMove;
        name(d.left);
        name(d.right);
        name(d.back);
        name(d.forward);
    }
    for (const auto& binding : layout_.buttons)
    {
        word(binding.bit);
        name(binding.action);
        byte(static_cast<uint8_t>(binding.trigger));
    }
    return hash;
}

void InputCommandStream::Sample(const InputActionSet& actions)
{
    if (!configured_) return;
    if (layout_.digitalMove)
    {
        const auto& d = *layout_.digitalMove;
        const auto down = [&](const std::string& id) { return actions.Held().contains(id) ? 1.f : 0.f; };
        move_ = {};
        move_.x = down(d.right) - down(d.left);
        move_.y = down(d.forward) - down(d.back);
    }
    else move_ = actions.Axis(layout_.move).value_or(AxisValue{});
    look_ = actions.Axis(layout_.look).value_or(AxisValue{});
    held_ = 0;
    for (const auto& binding : layout_.buttons)
    {
        auto& count = pulses_[std::countr_zero(binding.bit)];
        if (binding.trigger == CommandTrigger::Hold && actions.Held().contains(binding.action))
            held_ |= binding.bit;
        if (binding.trigger == CommandTrigger::Release)
        {
            for (const auto& release : actions.ReleaseEdges())
                if (release == binding.action && count < UINT16_MAX) ++count;
        }
        else
        {
            // A held action tapped between simulation ticks must still reach one tick.
            for (const auto& press : actions.Presses())
                if (press == binding.action && count < UINT16_MAX) ++count;
        }
    }
}

void InputCommandStream::CancelInput() noexcept
{
    move_ = look_ = {};
    held_ = 0;
    pulses_.fill(0);
}

void InputCommandStream::Reset() noexcept
{
    CancelInput();
    history_.Reset();
    generation_ = 0;
    retiredThrough_ = 0;
    sequence_ = lastTick_ = lastSent_ = lastAck_ = lastServerTick_ = 0;
}

QueueInputResult InputCommandStream::QueueTick(uint32_t tick, uint64_t clientTimeUs)
{
    return QueueLive(tick, clientTimeUs, nullptr);
}

QueueInputResult InputCommandStream::QueueLive(uint32_t tick, uint64_t clientTimeUs, InputCommand* captured)
{
    auto command = MakeInputCommand(sequence_ + 1, tick, clientTimeUs);
    command.flags = kRequestInputAck;
    const auto length = std::sqrt(move_.LengthSquared());
    const float scale = length > 1.f ? 1.f / length : 1.f;
    command.moveX = FixedFromFloat(move_.x * scale);
    command.moveY = FixedFromFloat(move_.y * scale);
    command.lookX = FixedFromFloat(look_.x);
    command.lookY = FixedFromFloat(look_.y);
    command.buttons = held_;
    for (size_t bit = 0; bit < pulses_.size(); ++bit)
        if (pulses_[bit]) command.buttons |= uint32_t{1} << bit;

    const auto result = Enqueue(command);
    if (result == QueueInputResult::Queued)
    {
        if (captured) *captured = command;
        for (auto& count : pulses_) if (count) --count;
    }
    return result;
}

QueueInputResult InputCommandStream::Enqueue(const InputCommand& command)
{
    const auto report = [&](QueueInputResult result, TraceReason reason) {
        if (auto* trace = InputTraceScope::Current()) trace->Command(reason, command);
        return result;
    };
    if (!configured_) return report(QueueInputResult::Unconfigured, TraceReason::NotConfigured);
    if (sequence_ == UINT32_MAX) return report(QueueInputResult::SequenceExhausted, TraceReason::Exhausted);
    if (sequence_ && command.simulationTick <= lastTick_)
        return report(QueueInputResult::StaleTick, TraceReason::Stale);
    if (!history_.PushLocal(command)) return report(QueueInputResult::Full, TraceReason::Full);
    ++sequence_;
    lastTick_ = command.simulationTick;
    return report(QueueInputResult::Queued, TraceReason::Queued);
}

size_t InputCommandStream::Flush(const std::function<bool(const InputCommand&)>& send)
{
    if (!send) return 0;
    size_t count = 0;
    const auto binding = generation_;
    for (const auto& command : history_.PeekPending())
    {
        const bool sent = send(command);
        if (auto* trace = InputTraceScope::Current())
            trace->Transport(sent ? TraceReason::Sent : TraceReason::Retry, command);
        if (!sent) break;
        ++count;
        // A synchronous send callback may deliver a new binding. PeekPending
        // returned a copy, so stop before relabeling any remaining commands.
        if (binding != generation_) break;
        lastSent_ = command.sequence;
        history_.MarkSent(lastSent_);
    }
    return count;
}

size_t InputCommandStream::FlushZone(const std::function<bool(std::span<const uint8_t>)>& send)
{
    if (!send) return 0;
    return Flush([&](const auto& command) {
        if (generation_) return send(ZoneInputFrames::EncodeBound(command, generation_));
        return send(ZoneInputFrames::Encode(command));
    });
}

bool InputCommandStream::Acknowledge(uint32_t sequence, uint32_t serverTick)
{
    const bool valid = sequence > retiredThrough_ && sequence > lastAck_ &&
                       sequence <= lastSent_ && serverTick >= lastServerTick_;
    if (auto* trace = InputTraceScope::Current())
        trace->Transport(valid ? TraceReason::Acknowledged : TraceReason::RejectedAck,
                         MakeInputCommand(sequence, serverTick, 0));
    if (!valid) return false;
    history_.AckUpTo(sequence);
    lastAck_ = sequence;
    lastServerTick_ = serverTick;
    return true;
}

bool InputCommandStream::ReceiveZoneBinding(const Networking::Packet& packet)
{
    if (!packet.IsValid() || packet.GetType() != Networking::PacketType::InputBinding ||
        packet.GetPayloadSize() != sizeof(GenerationBytes)) return false;
    GenerationBytes bytes{};
    size_t offset = 0;
    if (!packet.Read(bytes, offset)) return false;
    const auto next = DecodeGeneration(bytes.data());
    if (!next || next < generation_) return false;
    if (next == generation_) return true;

    CancelInput();
    history_.Reset();
    retiredThrough_ = sequence_;
    lastSent_ = lastAck_;
    generation_ = next;
    return true;
}

bool InputCommandStream::ReceiveZoneAck(std::span<const uint8_t> frame)
{
    const auto extra = generation_ ? sizeof(GenerationBytes) : 0;
    if (frame.size() != Networking::PACKET_HEADER_SIZE + sizeof(InputAckPayload) + extra) return false;
    Networking::Packet packet;
    return Networking::Packet::Deserialize(frame.data(), frame.size(), packet) && ReceiveAck(packet);
}

bool InputCommandStream::ReceiveAck(const Networking::Packet& packet)
{
    if (!packet.IsValid() || packet.GetType() != Networking::PacketType::InputAck ||
        packet.GetPayloadSize() != sizeof(InputAckPayload) + (generation_ ? sizeof(GenerationBytes) : 0))
        return false;
    InputAckPayload ack{};
    size_t offset = 0;
    if (!packet.Read(ack, offset)) return false;
    if (generation_)
    {
        GenerationBytes bytes{};
        if (!packet.Read(bytes, offset) || DecodeGeneration(bytes.data()) != generation_) return false;
    }
    return Acknowledge(ack.lastProcessedSequence, ack.serverTick);
}
} // namespace SagaEngine::Input
