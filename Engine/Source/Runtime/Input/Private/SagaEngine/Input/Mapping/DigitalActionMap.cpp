// SPDX-License-Identifier: MPL-2.0
#include "SagaEngine/Input/Mapping/DigitalActionMap.h"

#include "SagaEngine/Input/Frames/OrderedInputEvents.h"

#include <algorithm>
#include <cmath>
#include <type_traits>
#include <utility>

namespace SagaEngine::Input
{
namespace
{
struct ControlName { std::string_view name; DigitalControl control; };

constexpr ControlName keys[] = {
    {"Enter", KeyCode::Enter}, {"Space", KeyCode::Space}, {"Escape", KeyCode::Escape},
    {"Tab", KeyCode::Tab}, {"Backspace", KeyCode::Backspace}, {"Left", KeyCode::Left},
    {"Right", KeyCode::Right}, {"Up", KeyCode::Up}, {"Down", KeyCode::Down}
};
constexpr ControlName mouse[] = {
    {"Left", MouseButton::Left}, {"Right", MouseButton::Right}, {"Middle", MouseButton::Middle},
    {"X1", MouseButton::X1}, {"X2", MouseButton::X2}
};
constexpr ControlName touch[] = {
    {"Contact", TouchButton::Contact}, {"Tap", TouchButton::Tap}, {"DoubleTap", TouchButton::DoubleTap},
    {"LongPress", TouchButton::LongPress}, {"SwipeLeft", TouchButton::SwipeLeft},
    {"SwipeRight", TouchButton::SwipeRight}, {"SwipeUp", TouchButton::SwipeUp}, {"SwipeDown", TouchButton::SwipeDown}
};
constexpr ControlName pad[] = {
    {"South", GamepadButton::South}, {"North", GamepadButton::North}, {"East", GamepadButton::East},
    {"West", GamepadButton::West}, {"Start", GamepadButton::Start}, {"Select", GamepadButton::Select},
    {"LeftBumper", GamepadButton::LeftBumper}, {"RightBumper", GamepadButton::RightBumper},
    {"LeftThumb", GamepadButton::LeftThumb}, {"RightThumb", GamepadButton::RightThumb},
    {"DPadUp", GamepadButton::DPadUp}, {"DPadDown", GamepadButton::DPadDown},
    {"DPadLeft", GamepadButton::DPadLeft}, {"DPadRight", GamepadButton::DPadRight}
};

template<size_t N>
std::optional<DigitalControl> Lookup(const ControlName (&names)[N], std::string_view name)
{
    for (const auto& entry : names)
        if (name == entry.name) return entry.control;
    return std::nullopt;
}
}

std::optional<DigitalControl> ParseDigitalControl(std::string_view device, std::string_view name)
{
    if (device == "Touch") return Lookup(touch, name);
    if (device == "Mouse") return Lookup(mouse, name);
    if (device == "Gamepad") return Lookup(pad, name);
    if (device != "Keyboard") return std::nullopt;
    if (name.size() == 1 && name[0] >= 'A' && name[0] <= 'Z')
        return static_cast<KeyCode>(static_cast<int>(KeyCode::A) + name[0] - 'A');
    if (name.size() == 1 && name[0] >= '0' && name[0] <= '9')
        return static_cast<KeyCode>(static_cast<int>(KeyCode::Num0) + name[0] - '0');
    return Lookup(keys, name);
}

std::optional<KeyboardKeys> ParseKeyboardKeys(std::string_view name)
{
    const auto first = name.find_first_not_of(" \t\r\n");
    if (first == std::string_view::npos) return {};
    name = name.substr(first, name.find_last_not_of(" \t\r\n") - first + 1);
    if (name.size() > 16) return {};
    const auto upper = [](char c) { return c >= 'a' && c <= 'z' ? char(c - 'a' + 'A') : c; };
    std::string key(name);
    std::transform(key.begin(), key.end(), key.begin(), upper);
    if (key.size() == 1)
    {
        if (const auto control = ParseDigitalControl("Keyboard", key))
            return KeyboardKeys{std::get<KeyCode>(*control)};
        return {};
    }
    if (key == "ESC") key = "ESCAPE";
    if (key == "RETURN") key = "ENTER";
    if (key == "SPACEBAR") key = "SPACE";
    if (key == "ARROWUP" || key == "ARROWDOWN" || key == "ARROWLEFT" || key == "ARROWRIGHT")
        key.erase(0, 5);
    for (const auto& entry : keys)
        if (std::equal(key.begin(), key.end(), entry.name.begin(), entry.name.end(),
                       [upper](char a, char b) { return a == upper(b); }))
            return KeyboardKeys{std::get<KeyCode>(entry.control)};

    if (key == "SHIFT") return KeyboardKeys{KeyCode::LShift, KeyCode::RShift};
    if (key == "CTRL" || key == "CONTROL") return KeyboardKeys{KeyCode::LCtrl, KeyCode::RCtrl};
    if (key == "ALT") return KeyboardKeys{KeyCode::LAlt, KeyCode::RAlt};
    static constexpr ControlName extra[] = {
        {"LSHIFT", KeyCode::LShift}, {"RSHIFT", KeyCode::RShift},
        {"LCTRL", KeyCode::LCtrl}, {"RCTRL", KeyCode::RCtrl},
        {"LALT", KeyCode::LAlt}, {"RALT", KeyCode::RAlt},
        {"HOME", KeyCode::Home}, {"END", KeyCode::End}, {"INSERT", KeyCode::Insert},
        {"DELETE", KeyCode::Delete}, {"PAGEUP", KeyCode::PageUp}, {"PAGEDOWN", KeyCode::PageDown}
    };
    if (const auto control = Lookup(extra, key)) return KeyboardKeys{std::get<KeyCode>(*control)};
    if (key.size() >= 2 && key[0] == 'F' && key[1] >= '1' && key[1] <= '9')
    {
        if (key.size() == 2) return KeyboardKeys{static_cast<KeyCode>(int(KeyCode::F1) + key[1] - '1')};
        if (key.size() == 3 && key[1] == '1' && key[2] >= '0' && key[2] <= '2')
            return KeyboardKeys{static_cast<KeyCode>(int(KeyCode::F10) + key[2] - '0')};
    }
    return {};
}

std::optional<std::string> CaptureDigitalControl(const RawInputFrame& raw, std::string_view device)
{
    using Type = RawInputFrame::DesktopEvent::Type;
    std::optional<std::string> result;
    auto lookup = [&](const auto& table, DigitalControl control)
    {
        for (const auto& entry : table)
            if (entry.control == control) { result.emplace(entry.name); break; }
    };
    VisitOrderedInputEvents(raw, [&](Type type, size_t index)
    {
        if (result) return;
        if (type == Type::Key)
        {
            const auto& key = raw.keys.at(index);
            if (!key.pressed || key.repeat) return;
            if (key.code == KeyCode::Escape) result = "Escape";
            else if (device == "Keyboard")
            {
                if (key.code >= KeyCode::A && key.code <= KeyCode::Z)
                    result.emplace(1, static_cast<char>('A' + int(key.code) - int(KeyCode::A)));
                else if (key.code >= KeyCode::Num0 && key.code <= KeyCode::Num9)
                    result.emplace(1, static_cast<char>('0' + int(key.code) - int(KeyCode::Num0)));
                else lookup(keys, key.code);
            }
        }
        else if (type == Type::MouseButton && device == "Mouse")
        {
            const auto& button = raw.mouseButtons.at(index);
            if (button.pressed) lookup(mouse, button.button);
        }
        else if (type == Type::GamepadButton && device == "Gamepad")
        {
            const auto& button = raw.gamepadButtons.at(index);
            if (button.pressed && button.deviceId != kInvalidDeviceId) lookup(pad, button.button);
        }
    });
    return result;
}

static InputChord DigitalChord(DigitalControl control)
{
    return std::visit([](auto key) -> InputChord
    {
        if constexpr (std::is_same_v<decltype(key), KeyCode>) return KeyChord{key};
        else if constexpr (std::is_same_v<decltype(key), MouseButton>) return MouseButtonChord{key};
        else if constexpr (std::is_same_v<decltype(key), TouchButton>) return TouchButtonChord{key};
        else return GamepadButtonChord{key};
    }, control);
}

std::optional<AxisBinding> ParseAxisBinding(ActionValueType type, std::string_view device,
    std::string_view control, std::string_view direction, AxisProcessor processor)
{
    if (type == ActionValueType::Button || !processor.Valid()) return {};
    const bool vector = type == ActionValueType::Axis2D;
    if (!vector && processor.invertY) return {};
    if (const auto key = ParseDigitalControl(device, control))
    {
        AxisDirection component;
        if (direction == "NegativeX") component = AxisDirection::NegativeX;
        else if (direction == "PositiveX") component = AxisDirection::PositiveX;
        else if (vector && direction == "NegativeY") component = AxisDirection::NegativeY;
        else if (vector && direction == "PositiveY") component = AxisDirection::PositiveY;
        else return {};
        return AxisBinding{DigitalChord(*key), component};
    }
    if (!direction.empty()) return {};
    if (device == "Touch")
    {
        const auto axis = control == "Drag" ? TouchAxis::Drag : control == "Pan" ? TouchAxis::Pan :
            control == "Pinch" ? TouchAxis::Pinch : control == "Rotate" ? TouchAxis::Rotate : TouchAxis::Unknown;
        if (axis == TouchAxis::Unknown || vector != (axis == TouchAxis::Drag || axis == TouchAxis::Pan)) return {};
        return AxisBinding{TouchAxisChord{axis, processor}, AxisDirection::Analog};
    }
    if (device == "Mouse")
    {
        // Mouse motion counts pixels, so a stick's dead zone and curve do not
        // apply; only turning an axis around does.
        const auto axis = control == "Motion" ? MouseAxis::Motion : control == "Wheel" ? MouseAxis::Wheel
                                                                                         : MouseAxis::Unknown;
        if (axis == MouseAxis::Unknown || vector != (axis == MouseAxis::Motion)) return {};
        return AxisBinding{MouseAxisChord{axis, processor.invertX, processor.invertY}, AxisDirection::Analog};
    }
    if (device != "Gamepad") return {};
    using A = GamepadAxis;
    GamepadAnalogChord chord{A::Unknown, A::Unknown, processor};
    if (vector && control == "LeftStick") { chord.x = A::LeftX; chord.y = A::LeftY; }
    else if (vector && control == "RightStick") { chord.x = A::RightX; chord.y = A::RightY; }
    else if (vector) return {};
    else if (control == "LeftX") chord.x = A::LeftX;
    else if (control == "LeftY") chord.x = A::LeftY;
    else if (control == "RightX") chord.x = A::RightX;
    else if (control == "RightY") chord.x = A::RightY;
    else if (control == "LeftTrigger") chord.x = A::LeftTrigger;
    else if (control == "RightTrigger") chord.x = A::RightTrigger;
    else return {};
    return AxisBinding{chord, AxisDirection::Analog};
}

InputActionSet::InputActionSet()
{
    // Unscoped v1 bindings live in an always-enabled base map.
    auto base = std::make_shared<InputActionMap>("");
    contexts_.emplace("", Context{base, 0, false});
    stack_.Push(std::move(base));
}

bool InputActionSet::DefineContext(std::string name, int priority, bool exclusive, bool enabled)
{
    if (name.empty() || contexts_.contains(name)) return false;
    contexts_.emplace(name, Context{std::make_shared<InputActionMap>(name), priority, exclusive});
    return !enabled || PushContext(name);
}

bool InputActionSet::PushContext(std::string_view name)
{
    const auto found = contexts_.find(name);
    if (name.empty() || found == contexts_.end()) return false;
    const auto& context = found->second;
    if (!stack_.Contains(name)) stack_.Push(context.map, context.priority, context.exclusive);
    return true;
}

bool InputActionSet::PopContext(std::string_view name)
{
    if (name.empty() || !contexts_.contains(name)) return false;
    stack_.Remove(name);
    return true;
}

bool InputActionSet::IsContextActive(std::string_view name) const
{
    return stack_.Contains(name);
}

bool InputActionSet::SetContextPriority(std::string_view name, int priority)
{
    const auto found = contexts_.find(name);
    if (name.empty() || found == contexts_.end()) return false;
    found->second.priority = priority;
    if (stack_.Contains(name)) stack_.SetPriority(name, priority);
    return true;
}

bool InputActionSet::Bind(std::string action, DigitalControl control,
                            std::string_view context, bool consumeInput)
{
    const auto target = contexts_.find(context);
    if (target == contexts_.end()) return false;
    if (action.empty() || std::visit([](auto key)
        { return key == decltype(key)::Unknown || key >= decltype(key)::COUNT; }, control))
        return false;
    const auto chord = DigitalChord(control);

    // Local IDs are dense and one-based. Names never become hashes or wire IDs.
    if (axes_.contains(action)) return false;
    const auto found = std::find_if(sources_.begin(), sources_.end(),
        [&](const Source& source) { return source.name == action; });
    if (found != sources_.end() && (found->derived || found->observer)) return false;
    const auto id = static_cast<InputActionId>(found - sources_.begin() + 1);
    if (!target->second.map->BindExclusive(id, chord, consumeInput)) return false;
    if (found == sources_.end()) sources_.push_back({std::move(action)});
    return true;
}

bool InputActionSet::ObserveKey(std::string name, KeyboardKeys keysToWatch, const std::set<std::string>& contexts)
{
    if (name.empty() || keysToWatch.first == KeyCode::Unknown || keysToWatch.first >= KeyCode::COUNT ||
        keysToWatch.second >= KeyCode::COUNT || contexts.empty() ||
        ValueType(name) || IsObservedKey(name)) return false;
    for (const auto& context : contexts)
        if (!contexts_.contains(context)) return false;

    // BindExclusive still enforces one owner per authored chord. A passive
    // listener can share W with a direction of Move, including when W and S
    // cancel each other on that axis. The resolver ORs routes with the same id.
    const auto id = static_cast<InputActionId>(sources_.size() + 1);
    for (const auto& context : contexts)
    {
        auto& map = *contexts_.at(context).map;
        map.Bind(id, KeyChord{keysToWatch.first}, false);
        if (keysToWatch.second != KeyCode::Unknown) map.Bind(id, KeyChord{keysToWatch.second}, false);
    }
    observedNames_.insert(name);
    sources_.push_back({std::move(name)});
    sources_.back().observer = true;
    return true;
}

void InputActionSet::AppendObservedKeys(std::set<std::string>& pressed, std::set<std::string>& held,
                                        std::set<std::string>& released) const
{
    pressed.insert(keyPresses_.begin(), keyPresses_.end());
    held.insert(keysHeld_.begin(), keysHeld_.end());
    released.insert(keysReleased_.begin(), keysReleased_.end());
}

bool InputActionSet::BindInteraction(std::string action, InteractionType type,
                                     const std::vector<std::string>& inputs,
                                     uint32_t durationMs, uint32_t windowMs)
{
    if (action.empty() || !ValidInteraction(type, inputs.size(), durationMs, windowMs) ||
        std::any_of(sources_.begin(), sources_.end(),
            [&](const Source& source) { return source.name == action; })) return false;
    InputInteraction rule{static_cast<InputActionId>(sources_.size() + 1), type, {}, durationMs, windowMs};
    for (const auto& name : inputs)
    {
        const auto source = std::find_if(sources_.begin(), sources_.end(),
            [&](const Source& entry) { return entry.name == name; });
        if (source == sources_.end() || source->axis || source->derived || source->observer) return false;
        rule.inputs.push_back(static_cast<InputActionId>(source - sources_.begin() + 1));
    }
    if (!resolver_.BindInteraction(std::move(rule))) return false;
    sources_.push_back({std::move(action)});
    sources_.back().derived = true;
    return true;
}

bool InputActionSet::BindAxis(std::string action, ActionValueType type, AxisBinding binding,
                              std::string_view context, bool consumeInput)
{
    const auto target = contexts_.find(context);
    if (target == contexts_.end() || action.empty() || type == ActionValueType::Button) return false;
    const auto* analog = std::get_if<GamepadAnalogChord>(&binding.chord);
    if (analog)
    {
        if (binding.direction != AxisDirection::Analog || !analog->processor.Valid() ||
            analog->x == GamepadAxis::Unknown || analog->x >= GamepadAxis::COUNT ||
            analog->y >= GamepadAxis::COUNT ||
            (analog->y != GamepadAxis::Unknown) != (type == ActionValueType::Axis2D)) return false;
        if (type == ActionValueType::Axis2D &&
            !(analog->x == GamepadAxis::LeftX && analog->y == GamepadAxis::LeftY) &&
            !(analog->x == GamepadAxis::RightX && analog->y == GamepadAxis::RightY)) return false;
    }
    else if (const auto* gesture = std::get_if<TouchAxisChord>(&binding.chord))
    {
        if (binding.direction != AxisDirection::Analog || !gesture->processor.Valid() ||
            gesture->axis == TouchAxis::Unknown || gesture->axis >= TouchAxis::COUNT ||
            (type == ActionValueType::Axis2D) !=
                (gesture->axis == TouchAxis::Drag || gesture->axis == TouchAxis::Pan)) return false;
    }
    else if (const auto* mouse = std::get_if<MouseAxisChord>(&binding.chord))
    {
        if (binding.direction != AxisDirection::Analog || mouse->axis == MouseAxis::Unknown ||
            mouse->axis >= MouseAxis::COUNT ||
            (type == ActionValueType::Axis2D) != (mouse->axis == MouseAxis::Motion)) return false;
    }
    else if (binding.direction == AxisDirection::Analog || binding.direction > AxisDirection::PositiveY ||
             std::holds_alternative<GamepadAxisChord>(binding.chord) ||
             (type == ActionValueType::Axis1D && (binding.direction == AxisDirection::NegativeY ||
                                                 binding.direction == AxisDirection::PositiveY))) return false;
    const auto existing = axes_.find(action);
    if (existing != axes_.end() && existing->second.type != type) return false;
    if (existing == axes_.end() && std::any_of(sources_.begin(), sources_.end(),
        [&](const Source& source) { return source.name == action; })) return false;
    const auto id = static_cast<InputActionId>(sources_.size() + 1);
    if (!target->second.map->BindExclusive(id, binding.chord, consumeInput)) return false;
    auto& state = axes_.try_emplace(action, AxisState{type}).first->second;
    sources_.push_back({std::move(action), &state, binding.direction});
    if (std::holds_alternative<MouseAxisChord>(binding.chord))
        pointerDeltas_.push_back({sources_.size() - 1});
    return true;
}

std::optional<ActionValueType> InputActionSet::ValueType(std::string_view name) const
{
    const auto axis = axes_.find(name);
    if (axis != axes_.end()) return axis->second.type;
    for (const auto& source : sources_)
        if (!source.observer && source.name == name) return ActionValueType::Button;
    return std::nullopt;
}

std::optional<AxisValue> InputActionSet::Axis(std::string_view name) const
{
    const auto found = axes_.find(name);
    if (found == axes_.end()) return {};
    return found->second.value;
}

void InputActionSet::Publish()
{
    for (const auto& event : events_)
    {
        auto& source = sources_.at(event.id - 1);
        if (source.observer)
        {
            if (event.state == ActionState::Pressed)
            {
                keysHeld_.insert(source.name);
                keyPresses_.insert(source.name);
            }
            else if (event.state == ActionState::Released)
            {
                keysHeld_.erase(source.name);
                keysReleased_.insert(source.name);
            }
            continue;
        }
        if (source.axis)
        {
            source.sample = {event.value, event.valueY};
            continue;
        }
        if (event.state == ActionState::Pressed)
        {
            held_.insert(source.name);
            presses_.push_back(source.name);
        }
        else if (event.state == ActionState::Released)
        {
            held_.erase(source.name);
            released_.insert(source.name);
            if (!event.cancelled) releaseEdges_.push_back(source.name);
        }
    }
    events_.clear();
    ResolveAxes();
}

void InputActionSet::ResolveAxes() noexcept
{
    if (axes_.empty()) return;
    for (auto& [_, axis] : axes_) axis.directions = 0;
    // Opposite directions cancel. Multiple keys for one direction count once.
    for (const auto& source : sources_)
        if (source.axis && source.direction != AxisDirection::Analog && source.sample.x != 0.f)
            source.axis->directions |= 1u << static_cast<unsigned>(source.direction);
    for (auto& [_, axis] : axes_)
    {
        const auto active = [&](AxisDirection direction) {
            return (axis.directions & (1u << static_cast<unsigned>(direction))) ? 1.f : 0.f;
        };
        auto& v = axis.value;
        v.x = active(AxisDirection::PositiveX) - active(AxisDirection::NegativeX);
        v.y = active(AxisDirection::PositiveY) - active(AxisDirection::NegativeY);
        if (v.LengthSquared() > 1.f)
        {
            const float scale = 1.f / std::sqrt(v.LengthSquared());
            v = {v.x * scale, v.y * scale};
        }
    }
    // Never mix X from one device with Y from another. Strongest source wins.
    for (const auto& source : sources_)
        if (source.axis && source.direction == AxisDirection::Analog &&
            source.sample.LengthSquared() > source.axis->value.LengthSquared())
            source.axis->value = source.sample;
}

void InputActionSet::AccumulatePointerDeltas()
{
    bool changed = false;
    for (auto& [index, delta] : pointerDeltas_)
    {
        auto& sample = sources_[index].sample;
        if (delta.x != 0.f || delta.y != 0.f) changed = true;
        delta.x += sample.x;
        delta.y += sample.y;
        sample = delta;
    }
    // Resolve again only when an earlier poll contributed to this tick.
    if (changed) ResolveAxes();
}

void InputActionSet::ClearPointerDeltas() noexcept
{
    bool changed = false;
    for (auto& [index, delta] : pointerDeltas_)
    {
        auto& sample = sources_[index].sample;
        if (sample.x != 0.f || sample.y != 0.f) changed = true;
        delta = {};
        sample = {};
    }
    if (changed) ResolveAxes();
}

void InputActionSet::Cancel()
{
    ClearPointerDeltas();
    keyPresses_.clear();
    keysReleased_.clear();
    presses_.clear();
    released_.clear();
    releaseEdges_.clear();
    for (auto& source : sources_) source.sample = {};
    resolver_.Cancel(0, events_);
    Publish();
}

void InputActionSet::Tap(DigitalControl control)
{
    resolver_.Tap(stack_, control, 0, events_);
    Publish();
}

bool InputActionSet::TriggerButton(const std::string& action)
{
    if (stack_.m_muted || IsObservedKey(action) || axes_.contains(action) || held_.contains(action) ||
        std::find(presses_.begin(), presses_.end(), action) != presses_.end()) return false;
    for (auto it = stack_.m_stack.rbegin(); it != stack_.m_stack.rend(); ++it)
    {
        for (const auto& binding : it->map->Bindings())
        {
            if (ActionName(binding.id) != action) continue;
            presses_.push_back(action);
            released_.insert(action);
            releaseEdges_.push_back(action);
            return true;
        }
        if (it->exclusive) break;
    }
    return false;
}

bool InputActionSet::CompatibleControls(const InputActionSet& candidate) const
{
    if (sources_.size() != candidate.sources_.size() ||
        contexts_.size() != candidate.contexts_.size()) return false;
    for (size_t n = 0; n < sources_.size(); ++n)
    {
        const auto& a = sources_[n];
        const auto& b = candidate.sources_[n];
        if (a.name != b.name || a.direction != b.direction || a.derived != b.derived || a.observer != b.observer ||
            bool(a.axis) != bool(b.axis) || (a.axis && a.axis->type != b.axis->type)) return false;
    }
    for (const auto& [name, context] : contexts_)
    {
        const auto it = candidate.contexts_.find(name);
        if (it == candidate.contexts_.end()) return false;
        const auto before = context.map->Bindings();
        const auto after = it->second.map->Bindings();
        if (before.size() != after.size()) return false;
        for (size_t n = 0; n < before.size(); ++n)
            if (before[n].id != after[n].id || before[n].consumeInput != after[n].consumeInput ||
                before[n].chord.index() != after[n].chord.index()) return false;
    }
    return true;
}

bool InputActionSet::ReplaceControls(InputActionSet&& candidate)
{
    if (this == &candidate || !CompatibleControls(candidate)) return false;
    for (auto& [name, context] : contexts_)
        *context.map = std::move(*candidate.contexts_.at(name).map);
    ++stack_.m_revision;
    return true;
}

void InputActionSet::Advance(const RawInputFrame& raw, bool muted)
{
    // Keep tracking physical state while listening. Switching back suppresses
    // captured controls until release, even if the next poll has no events.
    if (stack_.m_muted != muted)
    {
        stack_.m_muted = muted;
        ++stack_.m_revision;
    }
    keyPresses_.clear();
    keysReleased_.clear();
    presses_.clear();
    released_.clear();
    releaseEdges_.clear();
    if (!axes_.empty())
        for (auto& source : sources_)
            if (source.axis && source.direction == AxisDirection::Analog) source.sample = {};
    resolver_.Advance(stack_, raw, raw.frameIndex, events_);
    Publish();
}
} // namespace SagaEngine::Input
