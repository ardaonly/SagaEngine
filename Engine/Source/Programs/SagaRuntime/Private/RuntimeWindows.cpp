// SPDX-License-Identifier: MPL-2.0
#include "RuntimeWindows.h"

#include <cmath>

namespace SagaRuntimeApp
{
void RuntimeWindows::SetInteractive(bool enabled)
{
    interactive_ = enabled;
    Reset();
}

void RuntimeWindows::Reset()
{
    views_ = {};
    used_ = false;
    views_[0].open = interactive_;
}

void RuntimeWindows::View::Observe(const Saga::IWindow& window)
{
    ready = true;
    metrics = window.GetMetrics();
    Pair point{};
    if (window.GetPosition(point.x, point.y)) position = point;
    else position.reset();
    focused = window.HasFocus();
    unframed = window.IsBorderless();
    alpha = window.Opacity();
}

void RuntimeWindows::View::Apply(Saga::IWindow& window)
{
    if (borderless) window.SetBorderless(*borderless);
    if (size) (void)window.SetSize(size->x, size->y);
    if (move) window.SetPosition(move->x, move->y);
    if (opacity) (void)window.SetOpacity(*opacity);
    borderless.reset();
    size.reset();
    move.reset();
    opacity.reset();
    Observe(window);
}

bool RuntimeWindows::Command(const SagaEngine::Scripting::ScriptGraphicsRequest& request, float& result)
{
    using Op = SagaEngine::Scripting::ScriptGraphicsOperation;
    result = 0;
    const int slot = request.volume;
    if (slot < 0 || slot > kViews) return false;
    if (!interactive_) return true;
    used_ = true;
    auto& view = views_[slot];
    const auto& n = request.numbers;
    const auto integer = [](float x, int low, int high)
    {
        return x >= low && x <= high && std::trunc(x) == x;
    };
    switch (request.operation)
    {
    case Op::WindowAvailable: result = 1; break;
    case Op::WindowOpen:
    case Op::WindowResize:
        if (!slot || !integer(n[0], 1, 8192) || !integer(n[1], 1, 8192)) return false;
        if (request.operation == Op::WindowOpen)
        {
            if (view.open) break;
            view.open = true;
        }
        if (view.open) view.size = Pair{int(n[0]), int(n[1])};
        break;
    case Op::WindowClose:
        if (!slot) return false;
        view = {};
        break;
    case Op::WindowCamera:
        if (!slot || !view.open) return false;
        view.camera = request.entity;
        break;
    case Op::WindowMove:
        if (!slot || !view.open || !integer(n[0], -1000000, 1000000) ||
            !integer(n[1], -1000000, 1000000)) return false;
        view.move = Pair{int(n[0]), int(n[1])};
        break;
    case Op::WindowBorderless:
        if (!slot || !view.open) return false;
        view.borderless = n[0] != 0;
        break;
    case Op::WindowOpacity:
        if (!slot || !view.open || !(n[0] >= 0 && n[0] <= 1)) return false;
        view.opacity = n[0];
        break;
    case Op::WindowIsOpen: result = view.open; break;
    case Op::WindowReady: result = view.ready; break;
    case Op::WindowX: result = view.position ? float(view.position->x) : 0; break;
    case Op::WindowY: result = view.position ? float(view.position->y) : 0; break;
    case Op::WindowHasPosition: result = view.position.has_value(); break;
    case Op::WindowWidth: result = float(view.metrics.width); break;
    case Op::WindowHeight: result = float(view.metrics.height); break;
    case Op::WindowFocused: result = view.focused; break;
    case Op::WindowIsBorderless: result = view.unframed; break;
    case Op::WindowGetOpacity: result = view.alpha; break;
    default: return false;
    }
    return true;
}
} // namespace SagaRuntimeApp
