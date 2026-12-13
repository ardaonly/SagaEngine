// SPDX-License-Identifier: MPL-2.0
#include "SagaEngine/Input/Diagnostics/InputDebugger.h"
#include "SagaEngine/Input/Mapping/DigitalActionMap.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace SagaEngine::Input
{
namespace
{
template<size_t N>
void Copy(std::array<char, N>& dst, std::string_view text) noexcept
{
    size_t n = std::min(text.size(), N - 1);
    while (n && n < text.size() && (static_cast<unsigned char>(text[n]) & 0xc0) == 0x80) --n;
    std::copy_n(text.begin(), n, dst.begin());
    dst[n] = 0;
}

void KeyName(std::array<char, 32>& out, KeyCode code)
{
    const auto key = static_cast<unsigned>(code);
    if (code >= KeyCode::A && code <= KeyCode::Z)
        std::snprintf(out.data(), out.size(), "Key %c", 'A' + static_cast<int>(key) - 1);
    else if (code >= KeyCode::Num0 && code <= KeyCode::Num9)
        std::snprintf(out.data(), out.size(), "Key %u", key - static_cast<unsigned>(KeyCode::Num0));
    else if (code >= KeyCode::F1 && code <= KeyCode::F12)
        std::snprintf(out.data(), out.size(), "F%u", key - static_cast<unsigned>(KeyCode::F1) + 1);
    else
    {
        switch (code)
        {
        case KeyCode::Space: Copy(out, "Space"); break;
        case KeyCode::Escape: Copy(out, "Escape"); break;
        case KeyCode::Enter: Copy(out, "Enter"); break;
        case KeyCode::Tab: Copy(out, "Tab"); break;
        case KeyCode::LShift: Copy(out, "Left Shift"); break;
        case KeyCode::LCtrl: Copy(out, "Left Ctrl"); break;
        default: std::snprintf(out.data(), out.size(), "Key %u", key); break;
        }
    }
}
}

const char* TraceLabel(TraceStage stage) noexcept
{
    static constexpr const char* labels[] = {"Device", "Routing", "Action", "Interaction", "Command", "Transport"};
    static_assert(std::size(labels) == static_cast<size_t>(TraceStage::Count));
    const auto index = static_cast<size_t>(stage);
    return index < std::size(labels) ? labels[index] : "Unknown";
}

const char* TraceLabel(TraceReason reason) noexcept
{
    static constexpr const char* labels[] = {
        "Down", "Up", "OS repeat", "Cancelled", "Connected", "Disconnected", "Motion", "Scroll", "Axis",
        "Invalid input", "Unbound", "No change", "Muted", "Missing modifier", "Consumed", "Exclusive layer",
        "Await release", "Dead zone", "Routed", "Shared", "Pressed", "Released", "Held", "Analog",
        "Waiting", "Expired", "Performed", "Queued", "Replay", "Queue full", "Stale tick", "Not configured",
        "Sequence exhausted", "Incompatible replay", "Sent", "Retry", "ACK", "Rejected ACK"
    };
    static_assert(std::size(labels) == static_cast<size_t>(TraceReason::RejectedAck) + 1);
    const auto index = static_cast<size_t>(reason);
    return index < std::size(labels) ? labels[index] : "Unknown";
}

bool TraceProblem(TraceReason reason) noexcept
{
    switch (reason)
    {
    case TraceReason::Cancelled: case TraceReason::Invalid: case TraceReason::Unbound:
    case TraceReason::Muted: case TraceReason::MissingModifier: case TraceReason::Consumed:
    case TraceReason::Exclusive: case TraceReason::Suppressed: case TraceReason::Expired:
    case TraceReason::Full: case TraceReason::Stale: case TraceReason::NotConfigured:
    case TraceReason::Exhausted: case TraceReason::Incompatible: case TraceReason::Retry:
    case TraceReason::RejectedAck: return true;
    default: return false;
    }
}

InputDebugger::InputDebugger(size_t capacity)
    : records_(std::clamp<size_t>(capacity, 1, 65536)) {}

void InputDebugger::Clear() noexcept
{
    // Keep IDs monotonic so stale UI selections cannot alias newer records.
    size_ = total_ = problems_ = triggerSerial_ = 0;
    counts_.fill(0);
}

uint64_t InputDebugger::Count(TraceStage stage) const noexcept
{
    const auto index = static_cast<size_t>(stage);
    return index < counts_.size() ? counts_[index] : 0;
}

const InputTraceEvent* InputDebugger::At(size_t index) const noexcept
{
    if (index >= size_) return nullptr;
    return &records_[(total_ - size_ + index) % records_.size()];
}

const InputTraceEvent* InputDebugger::Find(uint64_t serial) const noexcept
{
    if (serial > serial_ || serial_ - serial >= size_) return nullptr;
    return At(size_ - 1 - static_cast<size_t>(serial_ - serial));
}

bool InputDebugger::Append(InputTraceEvent& event) noexcept
{
    event.serial = ++serial_;
    records_[total_++ % records_.size()] = event;
    if (size_ < records_.size()) ++size_;
    ++counts_[static_cast<size_t>(event.stage)];
    const bool issue = TraceProblem(event.reason);
    if (issue) ++problems_;
    return (trigger_ == TraceBreak::Problem && issue) ||
           (trigger_ == TraceBreak::ActionPress && event.reason == TraceReason::Pressed &&
            (!action_ || action_ == event.action)) ||
           (trigger_ == TraceBreak::QueueFull && event.reason == TraceReason::Full);
}

thread_local InputTraceScope* InputTraceScope::current_ = nullptr;

InputTraceScope::InputTraceScope(InputDebugger& debugger, uint32_t tick, const InputActionSet* actions,
                                 NameLookup lookup) noexcept
    : previous_(current_), debugger_(debugger), actions_(actions), lookup_(lookup), tick_(tick)
{
    current_ = debugger.paused_ ? nullptr : this;
    if (current_) frame_ = ++debugger.frame_;
}

InputTraceScope::~InputTraceScope()
{
    if (current_ == this && (stop_ || debugger_.step_)) debugger_.Pause();
    current_ = previous_;
}

void InputTraceScope::Emit(TraceStage stage, TraceReason reason, InputActionId id, float x, float y,
                           std::string_view context, std::string_view owner, const InputCommand* cmd) noexcept
{
    if (current_ != this || debugger_.paused_) return;
    InputTraceEvent event;
    event.stage = stage;
    event.reason = reason;
    event.frame = frame_;
    event.tick = tick_;
    event.ordinal = ordinal_;
    event.timestampUs = timestampUs_;
    event.device = device_;
    event.surface = surface_;
    event.finger = finger_;
    event.pressure = pressure_;
    event.control = control_;
    event.action = id;
    if (id && actions_) Copy(event.name, actions_->ActionName(id));
    if (id && lookup_) Copy(event.name, lookup_(id));
    Copy(event.context, context);
    Copy(event.owner, owner);
    event.x = x;
    event.y = y;
    if (cmd)
    {
        event.command = *cmd;
        event.timestampUs = cmd->clientTimeUs;
    }
    if (debugger_.Append(event) && !stop_)
    {
        debugger_.triggerSerial_ = event.serial;
        stop_ = true;
    }
}

void InputTraceScope::FinishDevice() noexcept
{
    device_ = 0;
    surface_ = finger_ = 0;
    pressure_ = 0;
    control_.fill(0);
}

void InputTraceScope::FrameTime(uint64_t timeUs) noexcept
{
    FinishDevice();
    timestampUs_ = timeUs;
    ordinal_ = 0;
}

void InputTraceScope::Device(const RawInputFrame& raw, RawInputFrame::DesktopEvent::Type type, size_t index)
{
    using Type = RawInputFrame::DesktopEvent::Type;
    using R = TraceReason;
    if (type == Type::Text) return;
    FinishDevice();
    ++ordinal_;
    const auto button = [&](bool pressed, bool cancelled = false, bool repeat = false) {
        Emit(TraceStage::Device, cancelled ? R::Cancelled : repeat ? R::Repeat : pressed ? R::Down : R::Up);
    };
    switch (type)
    {
    case Type::Key: {
        const auto& e = raw.keys.at(index);
        timestampUs_ = e.timestampUs;
        KeyName(control_, e.code);
        button(e.pressed, e.cancelled, e.repeat);
        break;
    }
    case Type::MouseButton: {
        const auto& e = raw.mouseButtons.at(index);
        timestampUs_ = e.timestampUs;
        std::snprintf(control_.data(), control_.size(), "Mouse %u", static_cast<unsigned>(e.button));
        button(e.pressed, e.cancelled);
        break;
    }
    case Type::MouseMove: {
        const auto& e = raw.mouseMoves.at(index);
        timestampUs_ = e.timestampUs;
        Copy(control_, "Mouse delta");
        Emit(TraceStage::Device, R::Motion, 0, static_cast<float>(e.relX), static_cast<float>(e.relY));
        break;
    }
    case Type::MouseScroll: {
        const auto& e = raw.mouseScrolls.at(index);
        timestampUs_ = e.timestampUs;
        Copy(control_, "Wheel");
        Emit(TraceStage::Device, R::Scroll, 0, e.deltaX, e.deltaY);
        break;
    }
    case Type::GamepadButton: {
        const auto& e = raw.gamepadButtons.at(index);
        timestampUs_ = e.timestampUs;
        device_ = e.deviceId;
        std::snprintf(control_.data(), control_.size(), "Pad button %u", static_cast<unsigned>(e.button));
        button(e.pressed);
        break;
    }
    case Type::GamepadAxis: {
        const auto& e = raw.gamepadAxes.at(index);
        timestampUs_ = e.timestampUs;
        device_ = e.deviceId;
        static constexpr const char* axes[] = {"Unknown", "Left X", "Left Y", "Right X", "Right Y", "LT", "RT"};
        const auto axis = static_cast<size_t>(e.axis);
        Copy(control_, axis < std::size(axes) ? axes[axis] : "Unknown");
        Emit(TraceStage::Device, std::isfinite(e.value) ? R::Axis : R::Invalid, 0, e.value);
        break;
    }
    case Type::Touch: {
        const auto& e = raw.touches.at(index);
        timestampUs_ = e.timestampUs;
        surface_ = e.surface;
        finger_ = e.finger;
        pressure_ = e.pressure;
        Copy(control_, "Touch");
        const auto reason = e.phase == TouchPhase::Down ? R::Down : e.phase == TouchPhase::Up ? R::Up :
            e.phase == TouchPhase::Move ? R::Motion : R::Cancelled;
        Emit(TraceStage::Device, reason, 0, e.x, e.y);
        break;
    }
    case Type::GamepadConnection: {
        const auto& e = raw.gamepadConnections.at(index);
        timestampUs_ = e.timestampUs;
        device_ = e.deviceId;
        Copy(control_, "Gamepad");
        Emit(TraceStage::Device, e.connected ? R::Connected : R::Disconnected);
        break;
    }
    default: break;
    }
}

void InputTraceScope::Route(InputActionId id, TraceReason reason, std::string_view context,
                            std::string_view owner, float x, float y) noexcept
{
    Emit(TraceStage::Routing, reason, id, x, y, context, owner);
}

void InputTraceScope::Actions(std::span<const InputActionEvent> events) noexcept
{
    for (const auto& event : events)
    {
        const auto reason = event.state == ActionState::Pressed ? TraceReason::Pressed :
            event.state == ActionState::Held ? TraceReason::Held :
            event.state == ActionState::Released ? TraceReason::Released : TraceReason::Analog;
        Emit(TraceStage::Action, reason, event.id, event.value, event.valueY);
    }
}

void InputTraceScope::Interaction(InputActionId id, TraceReason reason, float elapsedMs, float targetMs) noexcept
{
    Emit(TraceStage::Interaction, reason, id, elapsedMs, targetMs);
}

void InputTraceScope::Command(TraceReason reason, const InputCommand& command) noexcept
{
    if (reason == TraceReason::Queued && replay_) reason = TraceReason::Replay;
    Emit(TraceStage::Command, reason, 0, FloatFromFixed(command.moveX), FloatFromFixed(command.moveY), {}, {}, &command);
}

void InputTraceScope::Transport(TraceReason reason, const InputCommand& command) noexcept
{
    Emit(TraceStage::Transport, reason, 0, 0, 0, {}, {}, &command);
}
} // namespace SagaEngine::Input
