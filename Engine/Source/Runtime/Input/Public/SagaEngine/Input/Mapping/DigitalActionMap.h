// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "SagaEngine/Input/Frames/RawInputFrame.h"

#include <cstddef>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace SagaEngine::Input
{
using DigitalControl = std::variant<KeyCode, MouseButton, GamepadButton>;

// Names serialized in project input maps. Physical controller instance ids are
// deliberately absent from bindings and are resolved when events arrive.
std::optional<DigitalControl> ParseDigitalControl(std::string_view device, std::string_view control);

class DigitalActionMap
{
public:
    bool Bind(std::string action, DigitalControl control);
    void Advance(const RawInputFrame& raw);
    void Cancel();
    // Append a synthetic tap without releasing a physical source already held.
    void Tap(DigitalControl control);
    std::string_view PreferredDevice() const noexcept { return preferredDevice_; }

    // Preserve press order (including two complete taps in one poll) for dispatch.
    const std::vector<std::string>& Presses() const noexcept { return presses_; }
    const std::set<std::string>& Held() const noexcept { return held_; }
    const std::set<std::string>& Released() const noexcept { return released_; }

private:
    void SetDown(DigitalControl control, DeviceId device, bool down);
    void Disconnect(DeviceId device);

    std::string_view preferredDevice_ = "Keyboard";
    std::map<DigitalControl, std::string> bindings_;
    std::set<std::pair<DigitalControl, DeviceId>> active_;
    std::map<std::string, std::size_t> counts_;
    std::vector<std::string> presses_;
    std::set<std::string> held_;
    std::set<std::string> released_;
};
} // namespace SagaEngine::Input
