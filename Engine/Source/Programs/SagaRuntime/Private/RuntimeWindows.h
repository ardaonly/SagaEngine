// SPDX-License-Identifier: MPL-2.0
#pragma once

#include <SagaEngine/Platform/IWindow.h>
#include <SagaEngine/Scripting/LowLevel/ISagaScriptHost.hpp>

#include <array>
#include <optional>

namespace SagaRuntimeApp
{
/// Scripts can ask for a view before the renderer exists. Only the display
/// thread creates windows and applies pending changes, once per frame.
class RuntimeWindows
{
public:
    static constexpr int kViews = 3;
    struct Pair { int x, y; };
    struct View
    {
        bool open = false, ready = false;
        SagaEngine::Scripting::ScriptEntityHandle camera{};
        std::optional<Pair> size, move;
        std::optional<bool> borderless;
        std::optional<float> opacity;

        // Observations, never inferred from a request to the window manager.
        Saga::WindowMetrics metrics{};
        std::optional<Pair> position;
        bool focused = false, unframed = false;
        float alpha = 0;

        void Observe(const Saga::IWindow& window);
        void Apply(Saga::IWindow& window);
    };

    void SetInteractive(bool enabled);
    void Reset();
    bool Command(const SagaEngine::Scripting::ScriptGraphicsRequest& request, float& result);
    View& At(int slot) { return views_.at(slot); }
    bool InUse() const noexcept { return used_; }

private:
    bool interactive_ = false, used_ = false;
    std::array<View, kViews + 1> views_{};
};
} // namespace SagaRuntimeApp
