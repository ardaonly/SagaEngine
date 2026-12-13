// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "SagaEngine/Input/Frames/RawInputFrame.h"
#include "SagaEngine/Input/Mapping/InputActionMap.h"
#include "SagaEngine/Input/Mapping/InputInteractions.h"
#include "SagaEngine/Input/Touch/TouchGestures.h"

#include <map>
#include <string_view>
#include <utility>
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

    [[nodiscard]] bool ConfigureTouch(TouchSettings settings) noexcept { return touch_.Configure(settings); }
    [[nodiscard]] const TouchGestures& Touch() const noexcept { return touch_; }
    bool BindInteraction(InputInteraction binding) { return interactions_.Bind(std::move(binding)); }
    void Cancel(uint32_t tick, std::vector<InputActionEvent>& events);
    void Tap(const InputActionMap& map, DigitalControl control, uint32_t tick,
             std::vector<InputActionEvent>& events);
    void Tap(const InputActionMapStack& stack, DigitalControl control, uint32_t tick,
             std::vector<InputActionEvent>& events);
    [[nodiscard]] std::string_view PreferredDevice() const noexcept { return preferredDevice_; }

private:
    struct Poll;
    InputInteractions interactions_;
    TouchGestures touch_;
    // A route is a physical slot and a logical action. A newly exposed route
    // cannot inherit a down edge from the context it just replaced.
    using Route = std::pair<size_t, InputActionId>;
    std::vector<Route> routes_, suppressed_;
    uint64_t revision_ = 0;
    InputState state_;
    std::map<DeviceId, GamepadState> pads_;
    std::vector<InputActionId> active_;
    std::vector<InputActionId> next_;
    std::string_view preferredDevice_ = "Keyboard";
};
} // namespace SagaEngine::Input
