// SPDX-License-Identifier: MPL-2.0
#include "SagaEngine/Input/Mapping/InputActionResolver.h"
#include "SagaEngine/Input/Frames/OrderedInputEvents.h"
#include "SagaEngine/Input/Diagnostics/InputDebugger.h"

#include <algorithm>
#include <bitset>
#include <cmath>
#include <type_traits>

namespace SagaEngine::Input
{
namespace
{
struct Maps
{
    const InputActionMap* single;
    std::span<const InputActionMapStack::Layer> stack;
    bool muted = false;
};

// Physical slots never alias across device families. A layer commits its
// claims after all its bindings have been evaluated, so peers can share a key.
constexpr size_t mouseBase = KeyboardState::kKeyCount;
constexpr size_t padBase = mouseBase + MouseState::kButtonCount;
constexpr size_t axisBase = padBase + GamepadState::kButtonCount;
constexpr size_t touchBase = axisBase + GamepadState::kAxisCount;
constexpr size_t gestureBase = touchBase + static_cast<size_t>(TouchButton::COUNT);
constexpr size_t mouseAxisBase = gestureBase + static_cast<size_t>(TouchAxis::COUNT);
constexpr size_t slotCount = mouseAxisBase + static_cast<size_t>(MouseAxis::COUNT);
using Claims = std::bitset<slotCount>;

template<class Code>
size_t Slot(Code code)
{
    if (code == Code::Unknown || code >= Code::COUNT) return slotCount;
    const auto index = static_cast<size_t>(code);
    if constexpr (std::is_same_v<Code, KeyCode>) return index;
    if constexpr (std::is_same_v<Code, MouseButton>) return mouseBase + index;
    if constexpr (std::is_same_v<Code, GamepadButton>) return padBase + index;
    if constexpr (std::is_same_v<Code, TouchButton>) return touchBase + index;
    if constexpr (std::is_same_v<Code, TouchAxis>) return gestureBase + index;
    if constexpr (std::is_same_v<Code, MouseAxis>) return mouseAxisBase + index;
    return axisBase + index;
}

bool Contains(const std::vector<InputActionId>& ids, InputActionId id)
{
    return std::find(ids.begin(), ids.end(), id) != ids.end();
}

struct PhysicalState
{
    const InputState& state;
    bool previous;
    const TouchGestures* touch = nullptr;
    TouchButton pulse = TouchButton::Unknown;
    /// How far the mouse moved and scrolled over the poll, up positive.
    AxisValue mouseMotion{};
    float mouseWheel = 0.f;

    bool Down(TouchButton button) const
    {
        return touch && (pulse == button || touch->Down(button));
    }

    bool Down(KeyCode key) const
    {
        return previous ? state.keyboard.WasDown(key) : state.keyboard.IsDown(key);
    }

    ModifierFlags Modifiers() const
    {
        ModifierFlags flags = ModifierFlags::None;
        if (Down(KeyCode::LShift) || Down(KeyCode::RShift)) flags = flags | ModifierFlags::Shift;
        if (Down(KeyCode::LCtrl) || Down(KeyCode::RCtrl)) flags = flags | ModifierFlags::Ctrl;
        if (Down(KeyCode::LAlt) || Down(KeyCode::RAlt)) flags = flags | ModifierFlags::Alt;
        if (Down(KeyCode::LMeta) || Down(KeyCode::RMeta)) flags = flags | ModifierFlags::Meta;
        return flags;
    }

    bool Down(MouseButton button) const
    {
        return previous ? state.mouse.buttonsPrevious.test(static_cast<size_t>(button))
                        : state.mouse.IsButtonDown(button);
    }

    bool Down(GamepadButton button) const
    {
        return previous ? state.gamepad.buttonsPrevious.test(static_cast<size_t>(button))
                        : state.gamepad.connected && state.gamepad.IsButtonDown(button);
    }
};

struct Routing
{
    using Route = std::pair<size_t, InputActionId>;
    std::vector<Route>& previous;
    std::vector<Route>& suppressed;
    bool switching;
    bool record;

    void Neutral(size_t slot, InputActionId id)
    {
        std::erase(suppressed, Route{slot, id});
    }

    bool Allow(size_t slot, InputActionId id)
    {
        const Route route{slot, id};
        if (std::find(suppressed.begin(), suppressed.end(), route) != suppressed.end()) return false;
        if (switching && std::find(previous.begin(), previous.end(), route) == previous.end())
        {
            suppressed.push_back(route);
            return false;
        }
        if (record) previous.push_back(route);
        return true;
    }
};

// Both snapshot and ordered event input use this binding traversal. Only
// active bindings participate in capture. Digital sources are ORed by ID.
void Sample(Maps maps, PhysicalState physical, std::vector<InputActionId>& down,
            uint32_t tick, std::vector<InputActionEvent>* analog,
            size_t pressed = slotCount, std::string_view* preferred = nullptr, Routing* routing = nullptr,
            InputTraceScope* trace = nullptr)
{
    down.clear();
    Claims blocked;
    const auto mods = physical.Modifiers();
    std::string_view owner;
    bool matched = false;
    if (trace && maps.muted && pressed != slotCount)
    {
        trace->Route(0, TraceReason::Muted, {});
        return;
    }
    const auto layer = [&](const InputActionMap& map)
    {
        Claims claims;
        const auto context = map.GetName().empty() ? std::string_view{"Default"} : map.GetName();
        for (const auto& binding : map.Bindings())
        {
            const auto decision = [&](TraceReason reason, float x = 0, float y = 0) {
                matched = true;
                trace->Route(binding.id, reason, context, owner, x, y);
            };
            std::visit([&](const auto& chord)
            {
                using T = std::decay_t<decltype(chord)>;
                if constexpr (std::is_same_v<T, TouchAxisChord>)
                {
                    const auto slot = Slot(chord.axis);
                    if (!physical.touch || slot == slotCount || !analog) return;
                    const auto sample = physical.touch->Axis(chord.axis);
                    const auto value = chord.processor.Apply(sample.x, sample.y);
                    if (!value.LengthSquared())
                    {
                        if (routing) routing->Neutral(slot, binding.id);
                        if (trace && sample.LengthSquared()) decision(TraceReason::DeadZone);
                        return;
                    }
                    if (blocked.test(slot))
                    {
                        if (trace) decision(TraceReason::Consumed);
                        return;
                    }
                    if (binding.consumeInput) claims.set(slot);
                    if (routing && !routing->Allow(slot, binding.id)) return;
                    if (trace) decision(binding.consumeInput ? TraceReason::Routed : TraceReason::Shared, value.x, value.y);
                    analog->push_back({binding.id, ActionState::Analog, value.x, tick, value.y});
                }
                else if constexpr (std::is_same_v<T, MouseAxisChord>)
                {
                    const auto slot = Slot(chord.axis);
                    if (physical.previous || slot == slotCount || !analog) return;
                    auto value = chord.axis == MouseAxis::Motion ? physical.mouseMotion
                                                                 : AxisValue{physical.mouseWheel, 0.f};
                    if (chord.invertX) value.x = -value.x;
                    if (chord.invertY) value.y = -value.y;
                    if (!value.LengthSquared() || !std::isfinite(value.x) || !std::isfinite(value.y))
                    {
                        if (routing) routing->Neutral(slot, binding.id);
                        return;
                    }
                    if (blocked.test(slot))
                    {
                        if (trace) decision(TraceReason::Consumed);
                        return;
                    }
                    if (binding.consumeInput) claims.set(slot);
                    if (routing && !routing->Allow(slot, binding.id)) return;
                    if (trace) decision(binding.consumeInput ? TraceReason::Routed : TraceReason::Shared, value.x, value.y);
                    analog->push_back({binding.id, ActionState::Analog, value.x, tick, value.y});
                }
                else if constexpr (std::is_same_v<T, GamepadAnalogChord>)
                {
                    if (physical.previous) return;
                    const auto x = Slot(chord.x);
                    const auto y = Slot(chord.y);
                    const bool pair = chord.y != GamepadAxis::Unknown;
                    if (x == slotCount || (pair && y == slotCount)) return;
                    const auto& pad = physical.state.gamepad;
                    auto input = pad.GetAxis(chord.x);
                    if (chord.x == GamepadAxis::LeftTrigger || chord.x == GamepadAxis::RightTrigger)
                        input = std::max(0.f, input);
                    const auto value = pad.connected
                        ? chord.processor.Apply(input, pair ? pad.GetAxis(chord.y) : 0.f)
                        : AxisValue{};
                    const bool observe = trace && pressed != slotCount && (pressed == x || (pair && pressed == y));
                    if (value.LengthSquared() == 0.f)
                    {
                        if (observe) decision(TraceReason::DeadZone);
                        if (routing) routing->Neutral(x, binding.id);
                        return;
                    }
                    if (blocked.test(x) || (pair && blocked.test(y)))
                    {
                        if (observe) decision(TraceReason::Consumed);
                        return;
                    }
                    if (binding.consumeInput)
                    {
                        claims.set(x);
                        if (pair) claims.set(y);
                    }
                    if (routing && !routing->Allow(x, binding.id))
                    {
                        if (observe || (trace && routing->switching)) decision(TraceReason::Suppressed);
                        return;
                    }
                    if (observe) decision(binding.consumeInput ? TraceReason::Routed : TraceReason::Shared,
                                          value.x, value.y);
                    if (preferred && (pressed == x || (pair && pressed == y))) *preferred = "Gamepad";
                    if (analog)
                        analog->push_back({binding.id, ActionState::Analog, value.x, tick, value.y});
                }
                else if constexpr (std::is_same_v<T, GamepadAxisChord>)
                {
                    const size_t slot = Slot(chord.axis);
                    if (slot == slotCount || !physical.state.gamepad.connected) return;
                    if (!analog && !(trace && pressed == slot)) return;
                    const float value = physical.state.gamepad.GetAxis(chord.axis) * chord.direction;
                    const float limit = std::clamp(chord.threshold, 0.f, 0.999f);
                    if (trace && pressed == slot)
                        decision(blocked.test(slot) ? TraceReason::Consumed : !(value > limit) ? TraceReason::DeadZone :
                            binding.consumeInput ? TraceReason::Routed : TraceReason::Shared, value, limit);
                    if (!analog || blocked.test(slot) || !std::isfinite(value) || !(value > limit)) return;
                    analog->push_back({binding.id, ActionState::Analog,
                        std::clamp((value - limit) / (1.f - limit), 0.f, 1.f), tick});
                    if (binding.consumeInput) claims.set(slot);
                }
                else
                {
                    const auto code = [&]
                    {
                        if constexpr (std::is_same_v<T, KeyChord>) return chord.key;
                        else return chord.button;
                    }();
                    const size_t slot = Slot(code);
                    if (slot == slotCount || !physical.Down(code)) return;
                    const bool observe = trace && pressed == slot;
                    if constexpr (std::is_same_v<T, KeyChord> || std::is_same_v<T, MouseButtonChord>)
                    {
                        if ((mods & chord.modifiers) != chord.modifiers)
                        {
                            if (observe) decision(TraceReason::MissingModifier);
                            return;
                        }
                    }
                    if (blocked.test(slot))
                    {
                        if (observe) decision(TraceReason::Consumed);
                        return;
                    }
                    if (binding.consumeInput) claims.set(slot);
                    if (routing && !routing->Allow(slot, binding.id))
                    {
                        if (observe || (trace && routing->switching)) decision(TraceReason::Suppressed);
                        return;
                    }
                    if (observe) decision(binding.consumeInput ? TraceReason::Routed : TraceReason::Shared);
                    if (preferred && pressed == slot)
                        *preferred = slot < mouseBase ? "Keyboard" : slot < padBase ? "Mouse" :
                                     slot < touchBase ? "Gamepad" : "Touch";
                    if (!Contains(down, binding.id)) down.push_back(binding.id);
                }
            }, binding.chord);
        }
        if (trace && pressed != slotCount && claims.test(pressed) && owner.empty()) owner = context;
        blocked |= claims;
    };
    if (maps.single) layer(*maps.single);
    for (auto it = maps.stack.rbegin(); it != maps.stack.rend(); ++it)
    {
        layer(*it->map);
        if (it->exclusive)
        {
            if (trace && pressed != slotCount && !matched)
            {
                trace->Route(0, TraceReason::Exclusive, {}, it->map->GetName());
                matched = true;
            }
            break;
        }
    }
    if (trace && pressed != slotCount && !matched) trace->Route(0, TraceReason::Unbound, {});
}

void Transitions(const std::vector<InputActionId>& before,
                 const std::vector<InputActionId>& after, uint32_t tick,
                 std::vector<InputActionEvent>& events, bool includeHeld,
                 InputInteractions* interactions = nullptr, bool cancelled = false)
{
    for (auto id : before)
        if (!Contains(after, id))
        {
            events.push_back({id, ActionState::Released, 0.f, tick, 0.f, cancelled});
            if (interactions) interactions->Edge(id, false, cancelled, tick, events);
        }
    for (auto id : after)
    {
        const bool held = Contains(before, id);
        if (!held || includeHeld)
        {
            events.push_back({id, held ? ActionState::Held : ActionState::Pressed, 1.f, tick});
            if (interactions && !held) interactions->Edge(id, true, false, tick, events);
        }
    }
}

void Snapshot(Maps maps, const InputState& state, uint32_t tick,
              std::vector<InputActionEvent>& events)
{
    std::vector<InputActionId> before, after;
    Sample(maps, {state, true}, before, tick, nullptr);
    const PhysicalState current{state, false, nullptr, TouchButton::Unknown,
        {static_cast<float>(state.mouse.relX), -static_cast<float>(state.mouse.relY)}, state.mouse.scrollY};
    Sample(maps, current, after, tick, &events);
    Transitions(before, after, tick, events, true);
}

using Type = RawInputFrame::DesktopEvent::Type;

} // namespace

void InputActionMap::Resolve(const InputState& state, uint32_t tick,
                             std::vector<InputActionEvent>& events) const
{
    Snapshot({this, {}}, state, tick, events);
}

std::vector<InputActionEvent> InputActionMapStack::ResolveAll(
    const InputState& state, uint32_t tick) const
{
    std::vector<InputActionEvent> events;
    Snapshot({nullptr, m_stack}, state, tick, events);
    return events;
}

// State lives on the stream. A poll borrows it, its maps and the output buffer.
struct InputActionResolver::Poll
{
    InputActionResolver& stream;
    Maps maps;
    uint32_t tick;
    std::vector<InputActionEvent>& events;
    InputTraceScope* trace = InputTraceScope::Current();
    size_t reported = events.size();
    AxisValue mouseMotion{};
    float mouseWheel = 0.f;

    void Report()
    {
        if (!trace || reported == events.size()) return;
        trace->Actions(std::span(events).subspan(reported));
        reported = events.size();
    }

    void Time(uint64_t timestampUs)
    {
        if (!stream.interactions_.Empty()) stream.interactions_.AdvanceTime(timestampUs, tick, events);
        if (stream.touch_.ContactCount() && stream.touch_.AdvanceTime(timestampUs))
            Resolve(HasBinding(TouchButton::LongPress) ? Slot(TouchButton::LongPress) : slotCount);
    }

    void Resolve(size_t pressed = slotCount, bool final = false, bool switching = false,
                 bool cancelled = false, TouchButton pulse = TouchButton::Unknown)
    {
        if (final) stream.routes_.clear();
        Routing routes{stream.routes_, stream.suppressed_, switching, final};
        // Mouse motion is the sum over the whole poll, so only the final pass reports it.
        const PhysicalState physical{stream.state_, false, &stream.touch_, pulse,
            final ? mouseMotion : AxisValue{}, final ? mouseWheel : 0.f};
        Sample(maps, physical, stream.next_, tick, final ? &events : nullptr,
               pressed, &stream.preferredDevice_, &routes, trace);
        Transitions(stream.active_, stream.next_, tick, events, false,
                    stream.interactions_.Empty() ? nullptr : &stream.interactions_, switching || cancelled);
        stream.active_.swap(stream.next_);
    }

    void Switch(uint64_t revision)
    {
        if (stream.revision_ == revision) return;
        stream.revision_ = revision;
        // A contact cannot start in one context and complete a tap in another.
        stream.touch_.Cancel();
        stream.interactions_.BreakSequences();
        Resolve(slotCount, false, true);
        Report();
    }

    void Rearm(size_t slot)
    {
        std::erase_if(stream.suppressed_, [slot](const auto& route) { return route.first == slot; });
    }

    template<class Code>
    void Set(Code code, bool down, bool cancelled = false)
    {
        if (Slot(code) == slotCount || PhysicalState{stream.state_, false}.Down(code) == down)
        {
            if (trace) trace->Route(0, Slot(code) == slotCount ? TraceReason::Invalid : TraceReason::Unchanged, {});
            return;
        }
        if constexpr (std::is_same_v<Code, KeyCode>)
            stream.state_.keyboard.SetDown(code, down);
        else if constexpr (std::is_same_v<Code, MouseButton>)
            stream.state_.mouse.SetButtonDown(code, down);
        else
        {
            stream.state_.gamepad.connected = true;
            stream.state_.gamepad.SetButtonDown(code, down);
        }
        if (!down) Rearm(Slot(code));
        Resolve(down ? Slot(code) : slotCount, false, false, cancelled);
    }

    GamepadState& Pad(DeviceId id)
    {
        auto& pad = stream.pads_[id];
        pad.deviceId = id;
        pad.connected = true;
        return pad;
    }

    void PadButton(const RawGamepadButtonEvent& button)
    {
        const auto code = button.button;
        if (button.deviceId == kInvalidDeviceId || Slot(code) == slotCount)
        {
            if (trace) trace->Route(0, TraceReason::Invalid, {});
            return;
        }
        auto& pad = Pad(button.deviceId);
        if (pad.IsButtonDown(code) == button.pressed)
        {
            if (trace) trace->Route(0, TraceReason::Unchanged, {});
            return;
        }
        pad.SetButtonDown(code, button.pressed);
        if (!button.pressed && std::any_of(stream.pads_.begin(), stream.pads_.end(),
            [code](const auto& source) { return source.second.IsButtonDown(code); }))
        {
            if (trace) trace->Route(0, TraceReason::Shared, {});
            return;
        }
        Set(code, button.pressed, button.cancelled);
    }

    void MergePads()
    {
        auto& aggregate = stream.state_.gamepad;
        aggregate.ClearCurrent();
        for (const auto& [_, pad] : stream.pads_) aggregate.Merge(pad);
    }

    void Disconnect(DeviceId id)
    {
        if (!stream.pads_.erase(id)) return;
        MergePads();
        for (size_t i = 1; i < GamepadState::kButtonCount; ++i)
            if (!stream.state_.gamepad.buttonsCurrent.test(i)) Rearm(padBase + i);
        if (stream.preferredDevice_ == "Gamepad" && stream.pads_.empty())
            stream.preferredDevice_ = "Keyboard";
        stream.interactions_.BreakSequences();
        Resolve(slotCount, false, false, true);
    }

    bool HasBinding(TouchButton button) const
    {
        const auto bound = [&](const InputActionMap& map) {
            for (const auto& binding : map.Bindings())
                if (const auto* chord = std::get_if<TouchButtonChord>(&binding.chord);
                    chord && chord->button == button) return true;
            return false;
        };
        if (maps.single) return bound(*maps.single);
        for (auto it = maps.stack.rbegin(); it != maps.stack.rend(); ++it)
        {
            if (bound(*it->map)) return true;
            if (it->exclusive) break;
        }
        return false;
    }

    void Pulse(TouchButton button)
    {
        Resolve(Slot(button), false, false, false, button);
        Resolve();
    }

    void Touch(const RawTouchEvent& event)
    {
        if (maps.muted) return;
        const bool cancel = event.phase == TouchPhase::Cancel || event.phase == TouchPhase::CancelAll ||
            !std::isfinite(event.x) || !std::isfinite(event.y) || !std::isfinite(event.pressure);
        if (!cancel) Time(event.timestampUs);
        const auto result = stream.touch_.Process(event);
        if (!result.accepted)
        {
            if (trace) trace->Route(0, TraceReason::Invalid, {});
            return;
        }
        if (result.cancelled) stream.interactions_.BreakSequences();
        if (!cancel) stream.preferredDevice_ = "Touch";
        const bool start = event.phase == TouchPhase::Down && !result.cancelled && HasBinding(TouchButton::Contact);
        Resolve(start ? Slot(TouchButton::Contact) : slotCount, false, false, result.cancelled);
        // A project without a double-tap binding must still receive two rapid taps.
        if (result.pulse == TouchButton::DoubleTap && !HasBinding(TouchButton::DoubleTap))
            Pulse(TouchButton::Tap);
        else if (result.pulse != TouchButton::Unknown) Pulse(result.pulse);
    }

    void Tap(DigitalControl control)
    {
        std::visit([&](auto code)
        {
            if (Slot(code) == slotCount || PhysicalState{stream.state_, false, &stream.touch_}.Down(code)) return;
            if constexpr (std::is_same_v<decltype(code), TouchButton>) Pulse(code);
            else
            {
                Set(code, true);
                Set(code, false);
            }
            Report();
        }, control);
    }

    void Run(const RawInputFrame& raw, const InputState* merged)
    {
        const size_t first = events.size();
        VisitOrderedInputEvents(raw, [&](Type type, size_t index)
        {
            if (trace && !maps.muted) trace->Device(raw, type, index);
            switch (type)
            {
            case Type::Touch:
                Touch(raw.touches.at(index));
                break;
            case Type::Key: {
                const auto& key = raw.keys.at(index);
                // A revoked press must leave the pending hold queue before time advances.
                if (key.cancelled) Set(key.code, false, true);
                else
                {
                    Time(key.timestampUs);
                    if (!key.repeat) Set(key.code, key.pressed);
                }
                break;
            }
            case Type::MouseButton: {
                const auto& mouse = raw.mouseButtons.at(index);
                if (mouse.cancelled) Set(mouse.button, false, true);
                else
                {
                    Time(mouse.timestampUs);
                    Set(mouse.button, mouse.pressed);
                }
                break;
            }
            case Type::MouseMove: {
                const auto& move = raw.mouseMoves.at(index);
                // Screen rows grow downward; moving the mouse up is positive, like a stick.
                mouseMotion.x += static_cast<float>(move.relX);
                mouseMotion.y -= static_cast<float>(move.relY);
                break;
            }
            case Type::MouseScroll:
                mouseWheel += raw.mouseScrolls.at(index).deltaY;
                break;
            case Type::GamepadAxis: {
                const auto& axis = raw.gamepadAxes.at(index);
                if (axis.deviceId == kInvalidDeviceId || Slot(axis.axis) == slotCount)
                {
                    if (trace) trace->Route(0, TraceReason::Invalid, {});
                    break;
                }
                Pad(axis.deviceId).SetAxis(axis.axis, std::isfinite(axis.value) ? axis.value : 0.f);
                MergePads();
                // Visit intermediate neutral samples to rearm within a single poll.
                if (axis.cancelled) Resolve(slotCount, false, false, true);
                else if (stream.state_.gamepad.deviceId == axis.deviceId) Resolve(Slot(axis.axis));
                else if (trace) trace->Route(0, TraceReason::Shared, {});
                break;
            }
            case Type::GamepadButton:
                if (!raw.gamepadButtons.at(index).cancelled) Time(raw.gamepadButtons.at(index).timestampUs);
                PadButton(raw.gamepadButtons.at(index));
                break;
            case Type::GamepadConnection: {
                const auto& link = raw.gamepadConnections.at(index);
                if (link.deviceId == kInvalidDeviceId) break;
                if (link.connected) Pad(link.deviceId);
                else Disconnect(link.deviceId);
                Time(link.timestampUs);
                break;
            }
            default: break;
            }
            Report();
        });
        if (trace) trace->FrameTime(raw.frameTimestampUs);

        // The registry also supports devices that publish snapshots only.
        if (merged)
        {
            stream.state_ = *merged;
            const PhysicalState snapshot{stream.state_, false};
            std::erase_if(stream.suppressed_, [&](const auto& route)
            {
                const auto slot = route.first;
                if (slot < mouseBase) return !snapshot.Down(static_cast<KeyCode>(slot));
                if (slot < padBase) return !snapshot.Down(static_cast<MouseButton>(slot - mouseBase));
                if (slot < axisBase) return !snapshot.Down(static_cast<GamepadButton>(slot - padBase));
                return false; // Analog rearming uses the binding's own dead zone.
            });
        }
        else MergePads();
        Time(raw.frameTimestampUs);
        Resolve(slotCount, true);
        stream.interactions_.Finish(first, tick, events);

        // Stable holds are reported once per poll, never once per raw event.
        const size_t last = events.size();
        for (auto id : stream.active_)
        {
            const bool pressed = std::any_of(events.begin() + first, events.begin() + last,
                [id](const auto& e) { return e.id == id && e.state == ActionState::Pressed; });
            if (!pressed) events.push_back({id, ActionState::Held, 1.f, tick});
        }
        Report();
    }
};

void InputActionResolver::Advance(const InputActionMap& map, const RawInputFrame& raw,
                                  uint32_t tick, std::vector<InputActionEvent>& events)
{
    Poll{*this, {&map, {}}, tick, events}.Run(raw, nullptr);
}

void InputActionResolver::Advance(const InputActionMapStack& stack, const RawInputFrame& raw,
                                  uint32_t tick, std::vector<InputActionEvent>& events,
                                  const InputState* merged)
{
    Maps maps{nullptr, stack.m_stack, stack.m_muted};
    if (stack.m_muted) maps.stack = {};
    Poll poll{*this, maps, tick, events};
    poll.Switch(stack.m_revision);
    poll.Run(raw, merged);
}

void InputActionResolver::Cancel(uint32_t tick, std::vector<InputActionEvent>& events)
{
    const auto first = events.size();
    for (auto id : active_) events.push_back({id, ActionState::Released, 0.f, tick, 0.f, true});
    interactions_.Cancel(tick, events);
    if (auto* trace = InputTraceScope::Current()) trace->Actions(std::span(events).subspan(first));
    routes_.clear();
    suppressed_.clear();
    active_.clear();
    pads_.clear();
    touch_.Cancel();
    state_ = {};
}

void InputActionResolver::Tap(const InputActionMap& map, DigitalControl control, uint32_t tick,
                              std::vector<InputActionEvent>& events)
{
    Poll{*this, {&map, {}}, tick, events}.Tap(control);
}

void InputActionResolver::Tap(const InputActionMapStack& stack, DigitalControl control,
                              uint32_t tick, std::vector<InputActionEvent>& events)
{
    Maps maps{nullptr, stack.m_stack, stack.m_muted};
    if (stack.m_muted) maps.stack = {};
    Poll poll{*this, maps, tick, events};
    poll.Switch(stack.m_revision);
    poll.Tap(control);
}
} // namespace SagaEngine::Input
