// SPDX-License-Identifier: MPL-2.0
#include "UiInputStream.h"

#include <algorithm>
#include <cstring>

namespace SagaEngine::UI
{
namespace
{
using Frame = Input::RawInputFrame;
using Event = Frame::DesktopEvent;
using Type = Event::Type;

template<class T>
void Append(Frame& frame, Type type, std::vector<T>& stream, const T& sample)
{
    frame.desktopOrder->push_back({type, stream.size()});
    stream.push_back(sample);
}

// SDL provides exact order. Other backends may omit it or order only desktop
// events. Keep all streams in that case, with deterministic timestamp ties.
template<class Visit>
void InOrder(const Frame& raw, Visit visit)
{
    const std::array sizes{raw.keys.size(), raw.mouseMoves.size(), raw.mouseButtons.size(),
        raw.mouseScrolls.size(), raw.text.size(), raw.gamepadButtons.size(),
        raw.gamepadConnections.size(), raw.gamepadAxes.size()};
    if (raw.desktopOrder)
    {
        std::array<std::size_t, sizes.size()> next{};
        const auto valid = [&](Event e)
        {
            const auto i = static_cast<std::size_t>(e.type);
            return i < sizes.size() && e.index == next[i]++ && e.index < sizes[i];
        };
        if (std::all_of(raw.desktopOrder->begin(), raw.desktopOrder->end(), valid) && next == sizes)
        {
            for (auto event : *raw.desktopOrder) visit(event);
            return;
        }
    }
    struct TimedEvent { std::uint64_t time; Event event; };
    std::vector<TimedEvent> events;
    const auto collect = [&](Type type, const auto& samples)
    {
        for (std::size_t i = 0; i < samples.size(); ++i)
            events.push_back({samples[i].timestampUs, {type, i}});
    };
    collect(Type::Key, raw.keys);
    collect(Type::MouseMove, raw.mouseMoves);
    collect(Type::MouseButton, raw.mouseButtons);
    collect(Type::MouseScroll, raw.mouseScrolls);
    collect(Type::Text, raw.text);
    collect(Type::GamepadConnection, raw.gamepadConnections);
    collect(Type::GamepadButton, raw.gamepadButtons);
    collect(Type::GamepadAxis, raw.gamepadAxes);
    std::stable_sort(events.begin(), events.end(),
        [](const auto& a, const auto& b) { return a.time < b.time; });
    for (const auto& item : events) visit(item.event);
}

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

// End the original press once. No owner inherits a hold or an auto-repeat.
void UiInputStream::Reconcile(IUiBackend& backend, const UiInputCaptureState& capture,
    const UiInputFrameOptions& options, std::uint64_t time)
{
    const bool active = options.focused && options.mapping.fit > 0;
    auto& game = result_.gameplay;
    const auto doc = capture.focusedSurface.document;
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
    Reconcile(backend, router.CaptureState(), options, raw.frameTimestampUs);
    if (!active)
    {
        keys_ = {};
        buttons_ = {};
        Dispatch(ui);
        return result_;
    }

    InOrder(raw, [&](Event sample)
    {
        const auto i = sample.index;
        switch (sample.type)
        {
        case Type::GamepadButton:
            return Append(game, sample.type, game.gamepadButtons, raw.gamepadButtons[i]);
        case Type::GamepadConnection:
            return Append(game, sample.type, game.gamepadConnections, raw.gamepadConnections[i]);
        case Type::GamepadAxis:
            return Append(game, sample.type, game.gamepadAxes, raw.gamepadAxes[i]);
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
        if (event.type == UiInputEventType::Key && !host && event.pressed && !event.repeat &&
            options.shortcut && options.shortcut(event.key))
        {
            press->owner = Owner::Suppressed;
            ++result_.hostEvents;
            Dispatch(ui);
            ui.Update(0);
            Reconcile(backend, router.CaptureState(), options, time);
            return;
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
                Reconcile(backend, router.CaptureState(), options, time);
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
