// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "SagaEngine/Input/Frames/RawInputFrame.h"
#include "SagaEngine/Input/Mapping/InputActionMap.h"

#include <map>
#include <string_view>
#include <vector>

namespace SagaEngine::Input
{
// One resolver per input stream. Maps contain bindings only and can be shared
// across independent players. Each poll appends ordered edges and stable holds.
class InputActionResolver
{
public:
    void Advance(const InputActionMap& map, const RawInputFrame& raw, uint32_t tick,
                 std::vector<InputActionEvent>& events);
    void Advance(const InputActionMapStack& stack, const RawInputFrame& raw, uint32_t tick,
                 std::vector<InputActionEvent>& events, const InputState* merged = nullptr);

    void Cancel(uint32_t tick, std::vector<InputActionEvent>& events);
    void Tap(const InputActionMap& map, DigitalControl control, uint32_t tick,
             std::vector<InputActionEvent>& events);
    [[nodiscard]] std::string_view PreferredDevice() const noexcept { return preferredDevice_; }

private:
    struct Poll;
    InputState state_;
    std::map<DeviceId, GamepadState> pads_;
    std::vector<InputActionId> active_;
    std::vector<InputActionId> next_;
    std::string_view preferredDevice_ = "Keyboard";
};
} // namespace SagaEngine::Input
