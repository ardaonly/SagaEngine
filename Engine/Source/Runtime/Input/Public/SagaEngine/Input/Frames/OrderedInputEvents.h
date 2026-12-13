// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "SagaEngine/Input/Frames/RawInputFrame.h"

#include <array>

namespace SagaEngine::Input
{
/// Visit each sample once, in poll order, without allocating or mutating the frame.
/// Each device batch is chronological. A missing, partial or invalid order falls
/// back to merging the batches by timestamp with deterministic ties.
template<class Visit>
void VisitOrderedInputEvents(const RawInputFrame& raw, Visit visit)
{
    using Type = RawInputFrame::DesktopEvent::Type;
    const std::array sizes{raw.keys.size(), raw.mouseMoves.size(), raw.mouseButtons.size(),
        raw.mouseScrolls.size(), raw.text.size(), raw.gamepadButtons.size(),
        raw.gamepadConnections.size(), raw.gamepadAxes.size(), raw.touches.size()};
    std::array<std::size_t, sizes.size()> next{};
    if (raw.desktopOrder)
    {
        // Validate before dispatch so an invalid suffix cannot replay a prefix.
        bool valid = true;
        for (const auto event : *raw.desktopOrder)
        {
            const auto i = static_cast<std::size_t>(event.type);
            if (i >= sizes.size() || event.index >= sizes[i] || event.index != next[i])
            {
                valid = false;
                break;
            }
            ++next[i];
        }
        if (valid && next == sizes)
        {
            for (const auto event : *raw.desktopOrder) visit(event.type, event.index);
            return;
        }
        next = {};
    }

    constexpr auto link = static_cast<std::size_t>(Type::GamepadConnection);
    for (;;)
    {
        std::size_t stream = sizes.size();
        std::uint64_t earliest = 0;
        const auto consider = [&](Type type, const auto& events)
        {
            const auto i = static_cast<std::size_t>(type);
            if (next[i] == events.size()) return;
            const auto time = events[next[i]].timestampUs;
            if (stream == sizes.size() || time < earliest)
            {
                stream = i;
                earliest = time;
            }
        };
        consider(Type::Key, raw.keys);
        consider(Type::MouseMove, raw.mouseMoves);
        consider(Type::MouseButton, raw.mouseButtons);
        consider(Type::MouseScroll, raw.mouseScrolls);
        consider(Type::Text, raw.text);
        // On a tie, connect before pad samples and disconnect after them.
        const auto& links = raw.gamepadConnections;
        if (next[link] < links.size() && links[next[link]].connected)
            consider(Type::GamepadConnection, links);
        consider(Type::GamepadButton, raw.gamepadButtons);
        consider(Type::GamepadAxis, raw.gamepadAxes);
        consider(Type::Touch, raw.touches);
        consider(Type::GamepadConnection, links);
        if (stream == sizes.size()) return;
        visit(static_cast<Type>(stream), next[stream]++);
    }
}
} // namespace SagaEngine::Input
