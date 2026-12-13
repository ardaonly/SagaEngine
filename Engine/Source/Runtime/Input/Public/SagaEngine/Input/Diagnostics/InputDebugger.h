// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "SagaEngine/Input/Commands/InputCommand.h"
#include "SagaEngine/Input/Frames/RawInputFrame.h"
#include "SagaEngine/Input/Mapping/InputAction.h"

#include <array>
#include <span>
#include <string_view>
#include <vector>

namespace SagaEngine::Input
{
class InputActionSet;

enum class TraceStage : uint8_t { Device, Routing, Action, Interaction, Command, Transport, Count };
enum class TraceReason : uint8_t
{
    Down, Up, Repeat, Cancelled, Connected, Disconnected, Motion, Scroll, Axis,
    Invalid, Unbound, Unchanged, Muted, MissingModifier, Consumed, Exclusive, Suppressed,
    DeadZone, Routed, Shared, Pressed, Released, Held, Analog, Waiting, Expired, Performed,
    Queued, Replay, Full, Stale, NotConfigured, Exhausted, Incompatible,
    Sent, Retry, Acknowledged, RejectedAck
};

[[nodiscard]] const char* TraceLabel(TraceStage stage) noexcept;
[[nodiscard]] const char* TraceLabel(TraceReason reason) noexcept;
[[nodiscard]] bool TraceProblem(TraceReason reason) noexcept;

// Names are copied, never borrowed from a profile or an action map. No text/IME payloads.
struct InputTraceEvent
{
    uint64_t serial = 0, frame = 0, timestampUs = 0;
    uint32_t tick = 0, ordinal = 0;
    TraceStage stage{};
    TraceReason reason{};
    DeviceId device = 0;
    uint64_t surface = 0, finger = 0;
    float pressure = 0;
    InputActionId action = 0;
    std::array<char, 32> control{};
    std::array<char, 48> name{}, context{}, owner{};
    float x = 0, y = 0;
    InputCommand command{};
};

enum class TraceBreak { Never, Problem, ActionPress, QueueFull };

// Single-threaded recorder. Storage is reserved up front. A breakpoint freezes
// the trace at the end of the scope and never pauses the simulation.
class InputDebugger
{
public:
    explicit InputDebugger(size_t capacity = 2048);
    InputDebugger(const InputDebugger&) = delete;
    InputDebugger& operator=(const InputDebugger&) = delete;
    void Clear() noexcept;
    void Pause() noexcept { paused_ = true; step_ = false; }
    void Resume() noexcept { paused_ = step_ = false; }
    void Step() noexcept { paused_ = false; step_ = true; }
    void BreakOn(TraceBreak trigger, InputActionId action = 0) noexcept
    { trigger_ = trigger; action_ = action; }
    [[nodiscard]] bool Paused() const noexcept { return paused_; }
    [[nodiscard]] size_t Size() const noexcept { return size_; }
    [[nodiscard]] size_t Capacity() const noexcept { return records_.size(); }
    [[nodiscard]] uint64_t Overwritten() const noexcept { return total_ - size_; }
    [[nodiscard]] uint64_t Problems() const noexcept { return problems_; }
    [[nodiscard]] uint64_t TriggerSerial() const noexcept { return triggerSerial_; }
    [[nodiscard]] uint64_t Count(TraceStage stage) const noexcept;
    // Oldest first. References are valid only until the next capture or clear.
    [[nodiscard]] const InputTraceEvent* At(size_t index) const noexcept;
    [[nodiscard]] const InputTraceEvent* Find(uint64_t serial) const noexcept;

private:
    friend class InputTraceScope;
    bool Append(InputTraceEvent& record) noexcept;
    std::vector<InputTraceEvent> records_;
    std::array<uint64_t, static_cast<size_t>(TraceStage::Count)> counts_{};
    uint64_t serial_ = 0, frame_ = 0, total_ = 0, problems_ = 0, triggerSerial_ = 0;
    size_t size_ = 0;
    TraceBreak trigger_ = TraceBreak::Never;
    InputActionId action_ = 0;
    bool paused_ = false, step_ = false;
};

// Place around one player's poll and/or fixed step on the owning thread.
// Nested scopes restore the previous observer. With no scope the hooks are inert.
class InputTraceScope
{
public:
    using NameLookup = std::string_view (*)(InputActionId);
    InputTraceScope(InputDebugger& debugger, uint32_t tick, const InputActionSet* actions = nullptr,
                    NameLookup lookup = nullptr) noexcept;
    ~InputTraceScope();
    InputTraceScope(const InputTraceScope&) = delete;
    InputTraceScope& operator=(const InputTraceScope&) = delete;
    [[nodiscard]] static InputTraceScope* Current() noexcept { return current_; }

    void Device(const RawInputFrame& raw, RawInputFrame::DesktopEvent::Type type, size_t index);
    void FinishDevice() noexcept;
    void FrameTime(uint64_t timeUs) noexcept;
    void Route(InputActionId id, TraceReason reason, std::string_view context,
               std::string_view owner = {}, float x = 0, float y = 0) noexcept;
    void Actions(std::span<const InputActionEvent> events) noexcept;
    void Interaction(InputActionId id, TraceReason reason, float elapsedMs, float targetMs) noexcept;
    void Command(TraceReason reason, const InputCommand& command) noexcept;
    void Transport(TraceReason reason, const InputCommand& command) noexcept;
    void SetReplay(bool value) noexcept { replay_ = value; }

private:
    void Emit(TraceStage stage, TraceReason reason, InputActionId id = 0, float x = 0, float y = 0,
              std::string_view context = {}, std::string_view owner = {},
              const InputCommand* command = nullptr) noexcept;
    static thread_local InputTraceScope* current_;
    InputTraceScope* previous_;
    InputDebugger& debugger_;
    const InputActionSet* actions_;
    NameLookup lookup_;
    uint64_t frame_ = 0, timestampUs_ = 0;
    uint32_t tick_, ordinal_ = 0;
    DeviceId device_ = 0;
    uint64_t surface_ = 0, finger_ = 0;
    float pressure_ = 0;
    std::array<char, 32> control_{};
    bool stop_ = false, replay_ = false;
};
} // namespace SagaEngine::Input
