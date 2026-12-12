// SPDX-License-Identifier: MPL-2.0
#include "SagaEngine/Input/Mapping/DigitalActionMap.h"

#include <algorithm>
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
    if (device == "Mouse") return Lookup(mouse, name);
    if (device == "Gamepad") return Lookup(pad, name);
    if (device != "Keyboard") return std::nullopt;
    if (name.size() == 1 && name[0] >= 'A' && name[0] <= 'Z')
        return static_cast<KeyCode>(static_cast<int>(KeyCode::A) + name[0] - 'A');
    if (name.size() == 1 && name[0] >= '0' && name[0] <= '9')
        return static_cast<KeyCode>(static_cast<int>(KeyCode::Num0) + name[0] - '0');
    return Lookup(keys, name);
}

DigitalActionMap::DigitalActionMap()
{
    // Unscoped v1 bindings live in an always-enabled base map.
    auto base = std::make_shared<InputActionMap>("");
    contexts_.emplace("", Context{base, 0, false});
    stack_.Push(std::move(base));
}

bool DigitalActionMap::DefineContext(std::string name, int priority, bool exclusive, bool enabled)
{
    if (name.empty() || contexts_.contains(name)) return false;
    contexts_.emplace(name, Context{std::make_shared<InputActionMap>(name), priority, exclusive});
    return !enabled || PushContext(name);
}

bool DigitalActionMap::PushContext(std::string_view name)
{
    const auto found = contexts_.find(name);
    if (name.empty() || found == contexts_.end()) return false;
    const auto& context = found->second;
    if (!stack_.Contains(name)) stack_.Push(context.map, context.priority, context.exclusive);
    return true;
}

bool DigitalActionMap::PopContext(std::string_view name)
{
    if (name.empty() || !contexts_.contains(name)) return false;
    stack_.Remove(name);
    return true;
}

bool DigitalActionMap::IsContextActive(std::string_view name) const
{
    return stack_.Contains(name);
}

bool DigitalActionMap::SetContextPriority(std::string_view name, int priority)
{
    const auto found = contexts_.find(name);
    if (name.empty() || found == contexts_.end()) return false;
    found->second.priority = priority;
    if (stack_.Contains(name)) stack_.SetPriority(name, priority);
    return true;
}

bool DigitalActionMap::Bind(std::string action, DigitalControl control,
                            std::string_view context, bool consumeInput)
{
    const auto target = contexts_.find(context);
    if (target == contexts_.end()) return false;
    if (action.empty() || std::visit([](auto key)
        { return key == decltype(key)::Unknown || key >= decltype(key)::COUNT; }, control))
        return false;
    const auto chord = std::visit([](auto key) -> InputChord
    {
        if constexpr (std::is_same_v<decltype(key), KeyCode>) return KeyChord{key};
        else if constexpr (std::is_same_v<decltype(key), MouseButton>) return MouseButtonChord{key};
        else return GamepadButtonChord{key};
    }, control);

    // Local IDs are dense and one-based. Names never become hashes or wire IDs.
    const auto found = std::find(names_.begin(), names_.end(), action);
    const auto id = static_cast<InputActionId>(found - names_.begin() + 1);
    if (!target->second.map->BindExclusive(id, chord, consumeInput)) return false;
    if (found == names_.end()) names_.push_back(std::move(action));
    return true;
}

void DigitalActionMap::Publish()
{
    for (const auto& event : events_)
    {
        const auto& name = names_.at(event.id - 1);
        if (event.state == ActionState::Pressed)
        {
            held_.insert(name);
            presses_.push_back(name);
        }
        else if (event.state == ActionState::Released)
        {
            held_.erase(name);
            released_.insert(name);
        }
    }
    events_.clear();
}

void DigitalActionMap::Cancel()
{
    presses_.clear();
    released_.clear();
    resolver_.Cancel(0, events_);
    Publish();
}

void DigitalActionMap::Tap(DigitalControl control)
{
    resolver_.Tap(stack_, control, 0, events_);
    Publish();
}

void DigitalActionMap::Advance(const RawInputFrame& raw)
{
    presses_.clear();
    released_.clear();
    resolver_.Advance(stack_, raw, raw.frameIndex, events_);
    Publish();
}
} // namespace SagaEngine::Input
