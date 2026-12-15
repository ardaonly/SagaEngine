// SPDX-License-Identifier: MPL-2.0
#include "UiInputStream.h"

#include <cmath>

namespace SagaEngine::UI
{
namespace
{
using Button = Input::GamepadButton;
using Axis = Input::GamepadAxis;
using Type = Input::RawInputFrame::DesktopEvent::Type;
constexpr float engage = 0.60f;
constexpr float neutral = 0.25f;
}

void UiInputStream::FinishNavigation(UiRuntimeContext& ui, IUiBackend& backend,
    const UiInputFrameOptions& options, std::uint64_t time)
{
    Dispatch(ui);
    ui.Update(0);
    Reconcile(ui, backend, ui.InputRouter().CaptureState(), options, time);
}

// End gameplay holds once, without manufacturing a disconnect or a completed tap.
// Keep the physical latch until release, even if a menu is opened and closed in one poll.
void UiInputStream::ReconcilePads(bool capture, std::uint64_t time)
{
    if (!capture) return;
    auto& game = result_.gameplay;
    for (auto& [id, pad] : pads_)
    {
        for (std::size_t i = 1; i < pad.buttons.size(); ++i)
        {
            if (pad.buttons[i] != Owner::Gameplay) continue;
            Append(game, Type::GamepadButton, game.gamepadButtons,
                   {id, static_cast<Button>(i), false, time, true});
            pad.buttons[i] = Owner::Suppressed;
        }
        for (std::size_t i = 1; i < pad.axes.size(); ++i)
        {
            auto& axis = pad.axes[i];
            if (axis.owner != Owner::Gameplay) continue;
            Append(game, Type::GamepadAxis, game.gamepadAxes,
                   {id, static_cast<Axis>(i), 0.f, time, true});
            axis.owner = axis.displaced ? Owner::Suppressed : Owner::None;
        }
    }
}

void UiInputStream::RoutePad(UiRuntimeContext& ui, IUiBackend& backend,
    const Input::RawInputFrame& raw, Input::RawInputFrame::DesktopEvent sample,
    const UiInputFrameOptions& options)
{
    const auto i = sample.index;
    auto& game = result_.gameplay;
    if (sample.type == Type::GamepadConnection)
    {
        const auto& link = raw.gamepadConnections[i];
        if (!link.connected)
        {
            pads_.erase(link.deviceId);
            if (lastPad_ == link.deviceId)
            {
                lastPad_ = Input::kInvalidDeviceId;
                result_.gamepadActive = false;
            }
        }
        return Append(game, sample.type, game.gamepadConnections, link);
    }

    const bool modal = options.gamepadNavigation && !ui.Screens().MenuStack().empty();
    const auto selectPad = [this](Input::DeviceId id) {
        lastPad_ = id;
        result_.gamepadActive = true;
    };
    UiNavigation command;
    std::uint64_t time;
    if (sample.type == Type::GamepadButton)
    {
        const auto& e = raw.gamepadButtons[i];
        if (e.deviceId == Input::kInvalidDeviceId || e.button == Button::Unknown || e.button >= Button::COUNT) return;
        auto& owner = pads_[e.deviceId].buttons[static_cast<std::size_t>(e.button)];
        if (!e.pressed || e.cancelled)
        {
            if (owner == Owner::Gameplay) Append(game, sample.type, game.gamepadButtons, e);
            owner = Owner::None;
            return;
        }
        if (owner != Owner::None) return;
        owner = Owner::Suppressed;
        if (options.hostGamepad) { ++result_.hostEvents; return; }
        selectPad(e.deviceId);
        if (options.gamepadShortcut && options.gamepadShortcut(e.button))
        {
            ++result_.hostEvents;
            return FinishNavigation(ui, backend, options, e.timestampUs);
        }
        if (!modal)
        {
            owner = Owner::Gameplay;
            return Append(game, sample.type, game.gamepadButtons, e);
        }
        time = e.timestampUs;
        ++result_.uiEvents;
        switch (e.button)
        {
        case Button::DPadUp: command = UiNavigation::Up; break;
        case Button::DPadDown: command = UiNavigation::Down; break;
        case Button::DPadLeft: command = UiNavigation::Left; break;
        case Button::DPadRight: command = UiNavigation::Right; break;
        case Button::South: command = UiNavigation::Activate; break;
        case Button::East:
            if (ui.Screens().NavigateBack().severity == UiDiagnosticSeverity::Error)
                ++result_.dispatchFailures;
            return FinishNavigation(ui, backend, options, time);
        default: return;
        }
    }
    else
    {
        const auto& e = raw.gamepadAxes[i];
        if (e.deviceId == Input::kInvalidDeviceId || e.axis == Axis::Unknown || e.axis >= Axis::COUNT ||
            !std::isfinite(e.value)) return;
        auto& axis = pads_[e.deviceId].axes[static_cast<std::size_t>(e.axis)];
        const float magnitude = std::abs(e.value);
        axis.displaced = magnitude > neutral;
        const int direction = e.value < 0 ? -1 : 1;
        const bool edge = magnitude >= engage && direction != axis.direction;
        if (edge) axis.direction = direction;
        if (magnitude <= neutral) axis.direction = 0;
        if (options.hostGamepad)
        {
            axis.owner = magnitude <= neutral ? Owner::None : Owner::Suppressed;
            ++result_.hostEvents;
            return;
        }
        if (axis.owner == Owner::Suppressed || (!modal && axis.owner == Owner::Ui))
        {
            if (magnitude <= neutral) axis = {};
            return;
        }
        if (edge) selectPad(e.deviceId);
        if (!modal)
        {
            axis.owner = e.value == 0.f ? Owner::None : Owner::Gameplay;
            return Append(game, sample.type, game.gamepadAxes, e);
        }
        axis.owner = magnitude <= neutral ? Owner::None : Owner::Ui;
        if (!edge) return;
        if (e.axis == Axis::LeftX) command = direction < 0 ? UiNavigation::Left : UiNavigation::Right;
        else if (e.axis == Axis::LeftY) command = direction < 0 ? UiNavigation::Up : UiNavigation::Down;
        else return;
        time = e.timestampUs;
        ++result_.uiEvents;
    }
    (void)backend.Navigate(ui.Screens().ActiveMenuDocument(), command);
    FinishNavigation(ui, backend, options, time);
}
} // namespace SagaEngine::UI
