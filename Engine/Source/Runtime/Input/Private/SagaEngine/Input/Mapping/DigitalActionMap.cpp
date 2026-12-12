// SPDX-License-Identifier: MPL-2.0
#include "SagaEngine/Input/Mapping/DigitalActionMap.h"

#include <algorithm>
#include <array>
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

bool DigitalActionMap::Bind(std::string action, DigitalControl control)
{
    if (std::visit([](auto key) { return key == decltype(key)::Unknown || key >= decltype(key)::COUNT; },
                   control)) return false;
    return !action.empty() && bindings_.emplace(control, std::move(action)).second;
}

void DigitalActionMap::SetDown(DigitalControl control, DeviceId device, bool down)
{
    auto binding = bindings_.find(control);
    if (binding == bindings_.end()) return;
    const auto& action = binding->second;
    auto source = std::pair{control, device};
    if (down)
    {
        if (!active_.insert(source).second) return;
        preferredDevice_ = std::holds_alternative<KeyCode>(control) ? "Keyboard" :
            std::holds_alternative<MouseButton>(control) ? "Mouse" : "Gamepad";
        if (++counts_[action] == 1)
        {
            held_.insert(action);
            presses_.push_back(action);
        }
    }
    else if (active_.erase(source))
    {
        if (--counts_.at(action) == 0)
        {
            held_.erase(action);
            released_.insert(action);
        }
    }
}

void DigitalActionMap::Disconnect(DeviceId device)
{
    for (auto it = active_.begin(); it != active_.end();)
    {
        const auto source = *it++;
        if (source.second == device && std::holds_alternative<GamepadButton>(source.first))
            SetDown(source.first, device, false);
    }
    if (preferredDevice_ == "Gamepad" &&
        std::none_of(active_.begin(), active_.end(), [](const auto& source)
        { return std::holds_alternative<GamepadButton>(source.first); }))
        preferredDevice_ = "Keyboard";
}

void DigitalActionMap::Cancel()
{
    presses_.clear();
    released_ = held_;
    held_.clear();
    active_.clear();
    counts_.clear();
}

void DigitalActionMap::Tap(DigitalControl control)
{
    if (active_.contains({control, kInvalidDeviceId})) return;
    SetDown(control, kInvalidDeviceId, true);
    SetDown(control, kInvalidDeviceId, false);
}

void DigitalActionMap::Advance(const RawInputFrame& raw)
{
    presses_.clear();
    released_.clear();
    using Type = RawInputFrame::DesktopEvent::Type;
    const auto apply = [&](Type type, size_t index)
    {
        switch (type)
        {
        case Type::Key: {
            const auto& key = raw.keys.at(index);
            if (!key.repeat) SetDown(key.code, 0, key.pressed);
            break;
        }
        case Type::MouseButton: {
            const auto& button = raw.mouseButtons.at(index);
            SetDown(button.button, 0, button.pressed);
            break;
        }
        case Type::GamepadButton: {
            const auto& button = raw.gamepadButtons.at(index);
            if (button.deviceId != kInvalidDeviceId)
                SetDown(button.button, button.deviceId, button.pressed);
            break;
        }
        case Type::GamepadConnection: {
            const auto& link = raw.gamepadConnections.at(index);
            if (!link.connected) Disconnect(link.deviceId);
            break;
        }
        default: break;
        }
    };
    if (raw.desktopOrder && !raw.desktopOrder->empty())
    {
        for (const auto& event : *raw.desktopOrder) apply(event.type, event.index);
        return;
    }

    // Backends without a poll-order stream supply chronological device batches.
    // Break timestamp ties by stream order, without sorting or copying events.
    constexpr std::array types{Type::Key, Type::MouseButton, Type::GamepadButton,
                               Type::GamepadConnection};
    std::array<size_t, types.size()> next{};
    for (;;)
    {
        size_t stream = types.size();
        uint64_t earliest = UINT64_MAX;
        auto consider = [&](size_t n, const auto& events)
        {
            if (next[n] == events.size()) return;
            const auto time = events[next[n]].timestampUs;
            if (stream == types.size() || time < earliest)
            {
                stream = n;
                earliest = time;
            }
        };
        consider(0, raw.keys);
        consider(1, raw.mouseButtons);
        consider(2, raw.gamepadButtons);
        consider(3, raw.gamepadConnections);
        if (stream == types.size()) break;
        apply(types[stream], next[stream]++);
    }
}
} // namespace SagaEngine::Input
