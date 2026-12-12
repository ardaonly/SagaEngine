// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "SagaEngine/Input/Mapping/InputActionResolver.h"

#include <cstddef>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace SagaEngine::Input
{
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
    std::string_view PreferredDevice() const noexcept { return resolver_.PreferredDevice(); }

    // Preserve press order (including two complete taps in one poll) for dispatch.
    const std::vector<std::string>& Presses() const noexcept { return presses_; }
    const std::set<std::string>& Held() const noexcept { return held_; }
    const std::set<std::string>& Released() const noexcept { return released_; }

private:
    void Publish();

    InputActionMap map_{"Runtime"};
    InputActionResolver resolver_;
    std::vector<std::string> names_;
    std::vector<InputActionEvent> events_;
    std::vector<std::string> presses_;
    std::set<std::string> held_;
    std::set<std::string> released_;
};
} // namespace SagaEngine::Input
