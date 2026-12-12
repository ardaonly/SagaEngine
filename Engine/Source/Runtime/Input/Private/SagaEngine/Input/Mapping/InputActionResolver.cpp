// SPDX-License-Identifier: MPL-2.0
#include "SagaEngine/Input/Mapping/InputActionResolver.h"
#include "SagaEngine/Input/Frames/OrderedInputEvents.h"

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
};

// Physical slots never alias across device families. A layer commits its
// claims after all its bindings have been evaluated, so peers can share a key.
constexpr size_t mouseBase = KeyboardState::kKeyCount;
constexpr size_t padBase = mouseBase + MouseState::kButtonCount;
constexpr size_t axisBase = padBase + GamepadState::kButtonCount;
constexpr size_t slotCount = axisBase + GamepadState::kAxisCount;
using Claims = std::bitset<slotCount>;

template<class Code>
size_t Slot(Code code)
{
    if (code == Code::Unknown || code >= Code::COUNT) return slotCount;
    const auto index = static_cast<size_t>(code);
    if constexpr (std::is_same_v<Code, KeyCode>) return index;
    if constexpr (std::is_same_v<Code, MouseButton>) return mouseBase + index;
    if constexpr (std::is_same_v<Code, GamepadButton>) return padBase + index;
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
            size_t pressed = slotCount, std::string_view* preferred = nullptr, Routing* routing = nullptr)
{
    down.clear();
    Claims blocked;
    const auto mods = physical.Modifiers();
    const auto layer = [&](const InputActionMap& map)
    {
        Claims claims;
        for (const auto& binding : map.Bindings())
        {
            std::visit([&](const auto& chord)
            {
                using T = std::decay_t<decltype(chord)>;
                if constexpr (std::is_same_v<T, GamepadAnalogChord>)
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
                    if (value.LengthSquared() == 0.f)
                    {
                        if (routing) routing->Neutral(x, binding.id);
                        return;
                    }
                    if (blocked.test(x) || (pair && blocked.test(y))) return;
                    if (binding.consumeInput)
                    {
                        claims.set(x);
                        if (pair) claims.set(y);
                    }
                    if (routing && !routing->Allow(x, binding.id)) return;
                    if (preferred && (pressed == x || (pair && pressed == y))) *preferred = "Gamepad";
                    if (analog)
                        analog->push_back({binding.id, ActionState::Analog, value.x, tick, value.y});
                }
                else if constexpr (std::is_same_v<T, GamepadAxisChord>)
                {
                    const size_t slot = Slot(chord.axis);
                    if (!analog || slot == slotCount || blocked.test(slot) ||
                        !physical.state.gamepad.connected) return;
                    const float value = physical.state.gamepad.GetAxis(chord.axis) * chord.direction;
                    const float limit = std::clamp(chord.threshold, 0.f, 0.999f);
                    if (!std::isfinite(value) || !(value > limit)) return;
                    analog->push_back({binding.id, ActionState::Analog,
                        std::clamp((value - limit) / (1.f - limit), 0.f, 1.f), tick});
                    if (binding.consumeInput) claims.set(slot);
                }
                else
                {
                    if constexpr (!std::is_same_v<T, GamepadButtonChord>)
                        if ((mods & chord.modifiers) != chord.modifiers) return;
                    const auto code = [&]
                    {
                        if constexpr (std::is_same_v<T, KeyChord>) return chord.key;
                        else return chord.button;
                    }();
                    const size_t slot = Slot(code);
                    if (slot == slotCount || blocked.test(slot) || !physical.Down(code)) return;
                    if (binding.consumeInput) claims.set(slot);
                    if (routing && !routing->Allow(slot, binding.id)) return;
                    if (preferred && pressed == slot)
                        *preferred = slot < mouseBase ? "Keyboard" : slot < padBase ? "Mouse" : "Gamepad";
                    if (!Contains(down, binding.id)) down.push_back(binding.id);
                }
            }, binding.chord);
        }
        blocked |= claims;
    };
    if (maps.single) layer(*maps.single);
    for (auto it = maps.stack.rbegin(); it != maps.stack.rend(); ++it)
    {
        layer(*it->map);
        if (it->exclusive) break;
    }
}

void Transitions(const std::vector<InputActionId>& before,
                 const std::vector<InputActionId>& after, uint32_t tick,
                 std::vector<InputActionEvent>& events, bool includeHeld,
                 InputInteractions* interactions = nullptr, bool cancelled = false)
{
    for (auto id : before)
        if (!Contains(after, id))
        {
            events.push_back({id, ActionState::Released, 0.f, tick});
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
    Sample(maps, {state, false}, after, tick, &events);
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

    void Time(uint64_t timestampUs)
    {
        if (!stream.interactions_.Empty()) stream.interactions_.AdvanceTime(timestampUs, tick, events);
    }

    void Resolve(size_t pressed = slotCount, bool final = false, bool switching = false,
                 bool cancelled = false)
    {
        if (final) stream.routes_.clear();
        Routing routes{stream.routes_, stream.suppressed_, switching, final};
        Sample(maps, {stream.state_, false}, stream.next_, tick, final ? &events : nullptr,
               pressed, &stream.preferredDevice_, &routes);
        Transitions(stream.active_, stream.next_, tick, events, false,
                    stream.interactions_.Empty() ? nullptr : &stream.interactions_, switching || cancelled);
        stream.active_.swap(stream.next_);
    }

    void Switch(uint64_t revision)
    {
        if (stream.revision_ == revision) return;
        stream.revision_ = revision;
        stream.interactions_.BreakSequences();
        Resolve(slotCount, false, true);
    }

    void Rearm(size_t slot)
    {
        std::erase_if(stream.suppressed_, [slot](const auto& route) { return route.first == slot; });
    }

    template<class Code>
    void Set(Code code, bool down, bool cancelled = false)
    {
        if (Slot(code) == slotCount || PhysicalState{stream.state_, false}.Down(code) == down) return;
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
        if (button.deviceId == kInvalidDeviceId || Slot(code) == slotCount) return;
        auto& pad = Pad(button.deviceId);
        if (pad.IsButtonDown(code) == button.pressed) return;
        pad.SetButtonDown(code, button.pressed);
        if (!button.pressed && std::any_of(stream.pads_.begin(), stream.pads_.end(),
            [code](const auto& source) { return source.second.IsButtonDown(code); })) return;
        Set(code, button.pressed);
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

    void Tap(DigitalControl control)
    {
        std::visit([&](auto code)
        {
            if (Slot(code) == slotCount || PhysicalState{stream.state_, false}.Down(code)) return;
            Set(code, true);
            Set(code, false);
        }, control);
    }

    void Run(const RawInputFrame& raw, const InputState* merged)
    {
        const size_t first = events.size();
        VisitOrderedInputEvents(raw, [&](Type type, size_t index)
        {
            switch (type)
            {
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
            case Type::GamepadAxis: {
                const auto& axis = raw.gamepadAxes.at(index);
                if (axis.deviceId == kInvalidDeviceId || Slot(axis.axis) == slotCount) break;
                Pad(axis.deviceId).SetAxis(axis.axis, std::isfinite(axis.value) ? axis.value : 0.f);
                MergePads();
                // Visit intermediate neutral samples to rearm within a single poll.
                if (stream.state_.gamepad.deviceId == axis.deviceId) Resolve(Slot(axis.axis));
                break;
            }
            case Type::GamepadButton:
                Time(raw.gamepadButtons.at(index).timestampUs);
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
        });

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
    Maps maps{nullptr, stack.m_stack};
    if (stack.m_muted) maps.stack = {};
    Poll poll{*this, maps, tick, events};
    poll.Switch(stack.m_revision);
    poll.Run(raw, merged);
}

void InputActionResolver::Cancel(uint32_t tick, std::vector<InputActionEvent>& events)
{
    for (auto id : active_) events.push_back({id, ActionState::Released, 0.f, tick});
    interactions_.Cancel(tick, events);
    routes_.clear();
    suppressed_.clear();
    active_.clear();
    pads_.clear();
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
    Maps maps{nullptr, stack.m_stack};
    if (stack.m_muted) maps.stack = {};
    Poll poll{*this, maps, tick, events};
    poll.Switch(stack.m_revision);
    poll.Tap(control);
}
} // namespace SagaEngine::Input
