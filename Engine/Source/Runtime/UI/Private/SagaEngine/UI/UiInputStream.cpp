// SPDX-License-Identifier: MPL-2.0
#include "UiInputStream.h"

#include "SagaEngine/Input/Frames/OrderedInputEvents.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace SagaEngine::UI
{
namespace
{
using Frame = Input::RawInputFrame;
using Event = Frame::DesktopEvent;
using Type = Event::Type;

bool Translate(const Frame& raw, Event sample, UiInputEvent& event, std::uint64_t& time)
{
    const auto i = sample.index;
    switch (sample.type)
    {
    case Type::Key:
    {
        const auto& key = raw.keys[i];
        if (key.code >= Input::KeyCode::COUNT) return false;
        event.type = UiInputEventType::Key;
        event.key = key.code;
        event.pressed = key.pressed;
        event.repeat = key.repeat;
        event.modifiers = key.modifiers;
        time = key.timestampUs;
        break;
    }
    case Type::Text:
        event.type = UiInputEventType::Text;
        std::memcpy(event.textUtf8, raw.text[i].utf8, sizeof(event.textUtf8) - 1);
        break;
    case Type::MouseMove:
        event.type = UiInputEventType::MouseMove;
        event.x = raw.mouseMoves[i].absX;
        event.y = raw.mouseMoves[i].absY;
        break;
    case Type::MouseButton:
    {
        const auto& button = raw.mouseButtons[i];
        if (button.button >= Input::MouseButton::COUNT) return false;
        event.type = UiInputEventType::MouseButton;
        event.mouseButton = button.button;
        event.pressed = button.pressed;
        event.x = button.x;
        event.y = button.y;
        time = button.timestampUs;
        break;
    }
    case Type::MouseScroll:
        event.type = UiInputEventType::MouseWheel;
        event.wheelX = raw.mouseScrolls[i].deltaX;
        event.wheelY = raw.mouseScrolls[i].deltaY;
        break;
    default:
        return false;
    }
    return true;
}
} // namespace

void UiInputStream::Dispatch(UiRuntimeContext& ui)
{
    for (const auto& result : ui.DispatchUiEvents())
        if (!result.Succeeded()) ++result_.dispatchFailures;
}

void UiInputStream::CancelTouch(IUiBackend& backend, Contact& touch, uint64_t time)
{
    if (touch.press.owner == Owner::Ui)
    {
        UiInputEvent cancel;
        cancel.type = UiInputEventType::MouseMove;
        cancel.x = cancel.y = -1;
        (void)backend.SubmitInput(cancel);
        cancel.type = UiInputEventType::MouseButton;
        cancel.mouseButton = Input::MouseButton::Left;
        cancel.pressed = false;
        (void)backend.SubmitInput(cancel);
    }
    if (touch.press.owner == Owner::Gameplay)
        Append(result_.gameplay, Type::Touch, result_.gameplay.touches,
               {touch.surface, touch.finger, Input::TouchPhase::Cancel, 0, 0, 0, time});
    touch = {};
}

void UiInputStream::RouteTouch(UiRuntimeContext& ui, IUiBackend& backend,
    const Input::RawTouchEvent& e, const UiInputFrameOptions& options)
{
    using Phase = Input::TouchPhase;
    auto& game = result_.gameplay;
    if (e.phase == Phase::CancelAll)
    {
        for (auto& t : touches_)
            if (t.press.owner == Owner::Ui) CancelTouch(backend, t, e.timestampUs);
        touches_ = {};
        gameplayTouch_ = false;
        Append(game, Type::Touch, game.touches, e);
        return;
    }
    auto it = std::find_if(touches_.begin(), touches_.end(), [&](const auto& t) {
        return t.press.owner != Owner::None && t.surface == e.surface && t.finger == e.finger;
    });
    const auto& capture = ui.InputRouter().CaptureState();
    if (e.phase == Phase::Down)
    {
        if (it != touches_.end()) return;
        if (options.hostMouse) { ++result_.hostEvents; return; }
        result_.gamepadActive = false;
        // The UI backend has one pointer. Never promote a secondary finger after a release.
        if (capture.mouseCaptured && std::any_of(touches_.begin(), touches_.end(),
            [](const auto& t) { return t.press.owner == Owner::Ui; })) return;
        it = std::find_if(touches_.begin(), touches_.end(),
            [](const auto& t) { return t.press.owner == Owner::None; });
        if (it == touches_.end()) return;
        *it = {e.surface, e.finger, {capture.mouseCaptured ? Owner::Ui : Owner::Gameplay,
                                    capture.focusedSurface.document}};
    }
    if (it == touches_.end()) return;
    if (e.phase == Phase::Cancel || !std::isfinite(e.x) || !std::isfinite(e.y) || !std::isfinite(e.pressure))
    {
        CancelTouch(backend, *it, e.timestampUs);
        return;
    }
    if (it->press.owner == Owner::Gameplay)
    {
        gameplayTouch_ = true;
        Append(game, Type::Touch, game.touches, e);
        if (e.phase == Phase::Up) *it = {};
        return;
    }

    const auto pixel = [](float value, int32_t extent) {
        return static_cast<int32_t>(std::min<double>(extent - 1, std::clamp<double>(value, 0, 1) * extent));
    };
    if (e.windowWidth <= 0 || e.windowHeight <= 0)
    {
        CancelTouch(backend, *it, e.timestampUs);
        return;
    }
    UiInputEvent pointer;
    pointer.type = UiInputEventType::MouseMove;
    const auto x = pointer.x = pixel(e.x, e.windowWidth);
    const auto y = pointer.y = pixel(e.y, e.windowHeight);
    if (!options.mapping.MapPointer(pointer.x, pointer.y))
    {
        CancelTouch(backend, *it, e.timestampUs);
        return;
    }
    result_.lastPointer = UiInputFrameResult::Pointer{x, y, pointer.x, pointer.y};
    (void)ui.SubmitInput(pointer);
    if (e.phase != Phase::Move)
    {
        pointer.type = UiInputEventType::MouseButton;
        pointer.pressed = e.phase == Phase::Down;
        pointer.mouseButton = Input::MouseButton::Left;
        if (e.phase == Phase::Up) *it = {};
        (void)ui.SubmitInput(pointer);
    }
    ++result_.uiEvents;
    FinishNavigation(ui, backend, options, e.timestampUs);
}

// End the original press once. No owner inherits a hold or an auto-repeat.
void UiInputStream::Reconcile(UiRuntimeContext& ui, IUiBackend& backend, const UiInputCaptureState& capture,
    const UiInputFrameOptions& options, std::uint64_t time)
{
    const bool active = options.focused && options.mapping.fit > 0;
    auto& game = result_.gameplay;
    const auto doc = capture.focusedSurface.document;
    ReconcilePads(!active || options.hostGamepad ||
        (options.gamepadNavigation && !ui.Screens().MenuStack().empty()), time);
    if (gameplayTouch_ && (!active || options.hostMouse || capture.mouseCaptured))
    {
        Append(game, Type::Touch, game.touches, {0, 0, Input::TouchPhase::CancelAll, 0, 0, 0, time});
        gameplayTouch_ = false;
        for (auto& t : touches_)
            if (t.press.owner == Owner::Gameplay) t = {};
    }
    for (auto& t : touches_)
        if (t.press.owner == Owner::Ui &&
            (!active || options.hostMouse || !capture.mouseCaptured || t.press.document != doc))
            CancelTouch(backend, t, time);
    const bool keyboard = capture.keyboardCaptured || capture.textInputActive;
    for (std::size_t i = 0; i < keys_.size(); ++i)
    {
        auto& key = keys_[i];
        if (key.owner == Owner::Gameplay && (!active || options.hostKeyboard || keyboard))
        {
            Append(game, Type::Key, game.keys, {static_cast<Input::KeyCode>(i), false,
                false, Input::ModifierFlags::None, time, true});
            key.owner = Owner::Suppressed;
        }
        if (key.owner == Owner::Ui && (!active || options.hostKeyboard || !keyboard || key.document != doc))
            key.owner = Owner::Suppressed;
    }
    for (std::size_t i = 0; i < buttons_.size(); ++i)
    {
        auto& button = buttons_[i];
        const auto code = static_cast<Input::MouseButton>(i);
        if (button.owner == Owner::Gameplay && (!active || options.hostMouse || capture.mouseCaptured))
        {
            Append(game, Type::MouseButton, game.mouseButtons, {code, false, 0, 0, 0, time, true});
            button.owner = Owner::Suppressed;
        }
        if (button.owner == Owner::Ui &&
            (!active || options.hostMouse || !capture.mouseCaptured || button.document != doc))
        {
            // Bypass the new capture policy to end a drag without clicking
            // the control that replaced the original target.
            UiInputEvent cancel;
            cancel.type = UiInputEventType::MouseMove;
            cancel.x = cancel.y = -1;
            (void)backend.SubmitInput(cancel);
            cancel.type = UiInputEventType::MouseButton;
            cancel.mouseButton = code;
            (void)backend.SubmitInput(cancel);
            button.owner = Owner::Suppressed;
        }
    }
}

const UiInputFrameResult& UiInputStream::Route(UiRuntimeContext& ui, IUiBackend& backend,
    const Frame& raw, const UiInputFrameOptions& options)
{
    auto& game = result_.gameplay;
    game.Clear();
    if (!game.desktopOrder) game.desktopOrder.emplace();
    game.frameIndex = raw.frameIndex;
    game.frameTimestampUs = raw.frameTimestampUs;
    result_.hostEvents = result_.uiEvents = result_.dispatchFailures = 0;
    result_.wantsTextInput = false;
    result_.lastPointer.reset();

    const bool active = options.focused && options.mapping.fit > 0;
    auto& router = ui.InputRouter();
    if (!active) router.ResetFrameCapture();
    Reconcile(ui, backend, router.CaptureState(), options, raw.frameTimestampUs);
    if (!active)
    {
        keys_ = {};
        buttons_ = {};
        // A release or unplug can arrive while the window is inactive. Observe
        // those edges without dispatching controls or inheriting a held press.
        UiInputFrameOptions inactive;
        inactive.hostGamepad = true;
        Input::VisitOrderedInputEvents(raw, [&](Type type, std::size_t i)
        {
            if (type == Type::GamepadButton || type == Type::GamepadAxis ||
                type == Type::GamepadConnection)
                RoutePad(ui, backend, raw, {type, i}, inactive);
        });
        lastPad_ = Input::kInvalidDeviceId;
        result_.gamepadActive = false;
        Dispatch(ui);
        return result_;
    }

    Input::VisitOrderedInputEvents(raw, [&](Type type, std::size_t i)
    {
        const Event sample{type, i};
        switch (sample.type)
        {
        case Type::Touch:
            return RouteTouch(ui, backend, raw.touches[i], options);
        case Type::GamepadButton:
        case Type::GamepadConnection:
        case Type::GamepadAxis:
            return RoutePad(ui, backend, raw, sample, options);
        default: break;
        }

        UiInputEvent event;
        auto time = raw.frameTimestampUs;
        if (!Translate(raw, sample, event, time)) return;
        Press* press = nullptr;
        if (sample.type == Type::Key) press = &keys_[static_cast<std::size_t>(event.key)];
        if (sample.type == Type::MouseButton) press = &buttons_[static_cast<std::size_t>(event.mouseButton)];
        const bool host = sample.type == Type::Key || sample.type == Type::Text
            ? options.hostKeyboard : options.hostMouse;
        const bool initialKey = event.type == UiInputEventType::Key && !host &&
                                event.pressed && !event.repeat;
        if (!host && (initialKey || event.type == UiInputEventType::Text ||
            event.type == UiInputEventType::MouseWheel ||
            (event.type == UiInputEventType::MouseButton && event.pressed) ||
            (sample.type == Type::MouseMove &&
                (raw.mouseMoves[i].relX || raw.mouseMoves[i].relY))))
            result_.gamepadActive = false;
        const bool shortcut = initialKey && options.shortcut && options.shortcut(event.key);
        const bool back = initialKey && !shortcut && options.navigateBackOnEscape &&
                          event.key == Input::KeyCode::Escape && !ui.Screens().MenuStack().empty();
        if (shortcut || back)
        {
            press->owner = Owner::Suppressed;
            if (back)
            {
                const auto result = ui.Screens().NavigateBack();
                if (result.severity == UiDiagnosticSeverity::Error) ++result_.dispatchFailures;
                ++result_.uiEvents;
            }
            else ++result_.hostEvents;
            FinishNavigation(ui, backend, options, time);
            return;
        }
        // Leave cursor movement and submission to native text controls.
        if (initialKey && !ui.Screens().MenuStack().empty() &&
            !router.CaptureState().textInputActive && event.modifiers == Input::ModifierFlags::None)
        {
            using Key = Input::KeyCode;
            std::optional<UiNavigation> move;
            switch (event.key)
            {
            case Key::Up: move = UiNavigation::Up; break;
            case Key::Down: move = UiNavigation::Down; break;
            case Key::Left: move = UiNavigation::Left; break;
            case Key::Right: move = UiNavigation::Right; break;
            case Key::Enter:
            case Key::NumPadEnter: move = UiNavigation::Activate; break;
            default: break;
            }
            if (move && backend.Navigate(ui.Screens().ActiveMenuDocument(), *move))
            {
                press->owner = Owner::Suppressed;
                ++result_.uiEvents;
                FinishNavigation(ui, backend, options, time);
                return;
            }
        }
        if (press && (!event.pressed || event.repeat))
        {
            const auto owner = press->owner;
            if (!event.pressed) *press = {};
            if (owner == Owner::Suppressed || owner == Owner::None) return;
        }
        if (host)
        {
            if (press && event.pressed) press->owner = Owner::Suppressed;
            ++result_.hostEvents;
            return;
        }
        if (sample.type == Type::MouseMove || sample.type == Type::MouseButton)
        {
            const auto x = event.x, y = event.y;
            if (!options.mapping.MapPointer(event.x, event.y)) return;
            result_.lastPointer = UiInputFrameResult::Pointer{x, y, event.x, event.y};
            if (sample.type == Type::MouseButton && router.CaptureState().mouseCaptured)
            {
                auto move = event;
                move.type = UiInputEventType::MouseMove;
                (void)ui.SubmitInput(move);
            }
        }
        const auto route = ui.SubmitInput(event);
        if (press && event.pressed)
            *press = {route.gameplayBlocked ? Owner::Ui : Owner::Gameplay,
                      route.captureState.focusedSurface.document};
        if (route.gameplayBlocked)
        {
            ++result_.uiEvents;
            Dispatch(ui);
            const auto& now = router.CaptureState();
            const auto& before = route.captureState;
            const bool changed = now.focusedSurface.document != before.focusedSurface.document;
            if (changed) ui.Update(0);
            if (changed ||
                now.keyboardCaptured != before.keyboardCaptured || now.mouseCaptured != before.mouseCaptured ||
                now.textInputActive != before.textInputActive)
                Reconcile(ui, backend, router.CaptureState(), options, time);
            return;
        }
        switch (sample.type)
        {
        case Type::Key: return Append(game, sample.type, game.keys, raw.keys[i]);
        case Type::Text: return Append(game, sample.type, game.text, raw.text[i]);
        case Type::MouseMove: return Append(game, sample.type, game.mouseMoves, raw.mouseMoves[i]);
        case Type::MouseButton: return Append(game, sample.type, game.mouseButtons, raw.mouseButtons[i]);
        case Type::MouseScroll: return Append(game, sample.type, game.mouseScrolls, raw.mouseScrolls[i]);
        default: break;
        }
    });
    result_.wantsTextInput = !options.hostKeyboard && router.CaptureState().textInputActive;
    return result_;
}
} // namespace SagaEngine::UI
