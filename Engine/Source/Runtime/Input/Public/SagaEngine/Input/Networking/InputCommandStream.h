// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "SagaEngine/Input/Commands/InputCommandBuffer.h"
#include "SagaEngine/Input/Commands/InputCommandSerializer.h"
#include "SagaEngine/Input/Mapping/DigitalActionMap.h"
#include "SagaEngine/Networking/ServerPacketNormalizer.h"

#include <array>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace SagaEngine::Input
{
enum class CommandTrigger { Press, Hold, Release };

struct CommandButtonBinding
{
    std::string action;
    uint32_t bit;
    CommandTrigger trigger = CommandTrigger::Press;
};

struct DigitalMoveBinding
{
    std::string left, right, back, forward;
};

struct InputCommandLayout
{
    std::string move;
    std::string look;
    std::vector<CommandButtonBinding> buttons;
    // Mutually exclusive with the analog move action. Uses resolved action state.
    std::optional<DigitalMoveBinding> digitalMove = std::nullopt;
};

// Transport state after a validated step. The sequence identifies the local
// command even if a delayed packet ran on a different server tick.
struct ZoneMotionState
{
    std::array<float, 3> position{};
    std::array<float, 3> velocity{};
};

// ZoneServer reads a length-prefixed frame. Replies share the same Packet
// envelope as the handshake and replication updates on the return stream.
struct ZoneInputFrames
{
    using Command = std::array<uint8_t, Networking::kServerPacketFrameHeaderSize +
                                        InputCommandSerializer::kWireSize>;
    static Command Encode(const InputCommand& command) noexcept;
    // The suffix is transport-only. Replays can bind the same 40-byte command to another actor.
    using BoundCommand = std::array<uint8_t, Networking::kServerPacketFrameHeaderSize +
                                            InputCommandSerializer::kWireSize + sizeof(uint64_t)>;
    static BoundCommand EncodeBound(const InputCommand& command, uint64_t generation) noexcept;
    static bool Decode(std::span<const uint8_t> payload, InputCommand& command, uint64_t& generation) noexcept;
    static std::vector<uint8_t> AcknowledgeMotion(uint32_t sequence, uint32_t tick,
                                                  uint64_t generation, const ZoneMotionState& state);
    static std::vector<uint8_t> Binding(uint64_t generation);
    static std::vector<uint8_t> Acknowledge(uint32_t sequence, uint32_t tick, uint64_t generation = 0);
};

enum class QueueInputResult { Queued, Unconfigured, StaleTick, Full, SequenceExhausted, IncompatibleReplay };

// One stream per connection. Poll, fixed step, send and ack run on the owning thread.
// Sequence numbers start at one. Reset only when establishing a fresh session.
class InputCommandStream
{
public:
    [[nodiscard]] bool Configure(const InputActionSet& actions, InputCommandLayout layout);
    void Sample(const InputActionSet& actions);
    void CancelInput() noexcept;
    void Reset() noexcept;
    [[nodiscard]] QueueInputResult QueueTick(uint32_t simulationTick, uint64_t clientTimeUs);

    // A failed enqueue leaves the same sequence and bytes pending for the next flush.
    size_t Flush(const std::function<bool(const InputCommand&)>& send);
    size_t FlushZone(const std::function<bool(std::span<const uint8_t>)>& send);
    // Apply between complete frames. Changing actors preserves the connection's sequence and clock.
    [[nodiscard]] bool ReceiveZoneBinding(const Networking::Packet& packet);
    [[nodiscard]] uint64_t ZoneGeneration() const noexcept { return generation_; }
    [[nodiscard]] bool ReceiveZoneAck(std::span<const uint8_t> frame);
    [[nodiscard]] std::optional<ZoneMotionState> ReceiveMotionAck(const Networking::Packet& packet);
    [[nodiscard]] bool ReceiveAck(const Networking::Packet& packet);
    [[nodiscard]] const InputCommandBuffer& History() const noexcept { return history_; }
    [[nodiscard]] uint32_t LastAck() const noexcept { return lastAck_; }
    [[nodiscard]] uint32_t LastServerTick() const noexcept { return lastServerTick_; }

private:
    friend class InputReplay;
    [[nodiscard]] uint64_t LayoutId() const noexcept;
    QueueInputResult QueueLive(uint32_t tick, uint64_t timeUs, InputCommand* captured);
    QueueInputResult Enqueue(const InputCommand& command);
    bool Acknowledge(uint32_t sequence, uint32_t serverTick);
    InputCommandBuffer history_;
    InputCommandLayout layout_;
    std::array<uint16_t, 32> pulses_{};
    AxisValue move_{}, look_{};
    uint32_t held_ = 0;
    uint32_t sequence_ = 0, lastTick_ = 0, lastSent_ = 0, lastAck_ = 0, lastServerTick_ = 0;
    bool configured_ = false;
    uint32_t retiredThrough_ = 0;
    uint64_t generation_ = 0;
};
} // namespace SagaEngine::Input
