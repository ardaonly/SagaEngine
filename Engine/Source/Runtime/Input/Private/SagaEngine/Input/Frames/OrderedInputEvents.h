// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "SagaEngine/Input/Frames/RawInputFrame.h"
#include <array>

namespace SagaEngine::Input::Detail
{
template<class Apply>
void VisitOrdered(const RawInputFrame& raw, Apply apply)
{
    using Type = RawInputFrame::DesktopEvent::Type;
    const size_t count = raw.keys.size() + raw.mouseButtons.size() + raw.mouseMoves.size() +
        raw.mouseScrolls.size() + raw.text.size() + raw.gamepadButtons.size() +
        raw.gamepadConnections.size() + raw.gamepadAxes.size();
    // Some backends only record keyboard and mouse ordering. A partial stream
    // must not silently drop controller events.
    if (raw.desktopOrder && raw.desktopOrder->size() == count)
    {
        for (const auto& event : *raw.desktopOrder) apply(event.type, event.index);
        return;
    }

    // Chronological batches without a poll-order stream use stable tie breaks.
    constexpr std::array types{Type::Key, Type::MouseButton, Type::GamepadButton,
                               Type::GamepadConnection, Type::GamepadAxis};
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
        // At equal timestamps, bracket button/axis events with connect and
        // disconnect. Exact hardware order is available in desktopOrder.
        const auto& links = raw.gamepadConnections;
        if (next[3] < links.size() && links[next[3]].connected) consider(3, links);
        consider(2, raw.gamepadButtons);
        consider(4, raw.gamepadAxes);
        consider(3, links);
        if (stream == types.size()) break;
        apply(types[stream], next[stream]++);
    }
}
} // namespace SagaEngine::Input::Detail
