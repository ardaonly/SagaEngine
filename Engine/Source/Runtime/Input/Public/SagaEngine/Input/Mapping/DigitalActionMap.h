// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "SagaEngine/Input/Mapping/InputActionResolver.h"

#include <cstddef>
#include <map>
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
    DigitalActionMap();
    // A stream owns its mutable bindings and activation history.
    DigitalActionMap(const DigitalActionMap&) = delete;
    DigitalActionMap& operator=(const DigitalActionMap&) = delete;
    DigitalActionMap(DigitalActionMap&&) = default;
    DigitalActionMap& operator=(DigitalActionMap&&) = default;
    bool DefineContext(std::string name, int priority, bool exclusive = false, bool enabled = false);
    bool PushContext(std::string_view name);
    bool PopContext(std::string_view name);
    bool IsContextActive(std::string_view name) const;
    bool SetContextPriority(std::string_view name, int priority);
    bool Bind(std::string action, DigitalControl control, std::string_view context = {},
              bool consumeInput = true);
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

    struct Context
    {
        std::shared_ptr<InputActionMap> map;
        int priority;
        bool exclusive;
    };
    std::map<std::string, Context, std::less<>> contexts_;
    InputActionMapStack stack_;
    InputActionResolver resolver_;
    std::vector<std::string> names_;
    std::vector<InputActionEvent> events_;
    std::vector<std::string> presses_;
    std::set<std::string> held_;
    std::set<std::string> released_;
};
} // namespace SagaEngine::Input
