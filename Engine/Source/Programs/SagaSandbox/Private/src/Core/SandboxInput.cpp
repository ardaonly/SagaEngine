// SPDX-License-Identifier: MPL-2.0
#include "SagaSandbox/Core/SandboxInput.h"
#include <SagaEngine/Input/Core/InputManager.h>
#include <SagaEngine/Input/Devices/KeyboardDevice.h>
#include <SagaEngine/Input/Devices/MouseDevice.h>
#include <algorithm>

namespace SagaSandbox
{
namespace Input = SagaEngine::Input;

bool SandboxInput::InitializeGameplay(Input::InputManager& manager) const
{
    if (!platform) return false;
    manager.RegisterDevice(Input::MakeKeyboardDevice(1));
    manager.RegisterDevice(Input::MakeMouseDevice(2));
    return true;
}

void SandboxInput::Poll(std::uint32_t tick)
{
    mouseCaptured = keyboardCaptured = debugText = runtimeText = false;
    if (!frame.desktopOrder) frame.desktopOrder.emplace();
    platform->PollRawEvents(frame);
    frame.frameIndex = tick;
}

void SandboxInput::ConsumeGameplay(Input::InputManager& manager)
{
    // A captured release must not leave the camera moving after the HUD closes.
    // Cancel only controls previously delivered to this scenario.
    using Type = Input::RawInputFrame::DesktopEvent::Type;
    const auto& held = manager.GetMergedState();
    const auto hudKey = [](const auto& e) { return e.code == Input::KeyCode::F1; };
    if (frame.desktopOrder && (keyboardCaptured || mouseCaptured ||
                               std::any_of(frame.keys.begin(), frame.keys.end(), hudKey)))
    {
        // Keep the exact order of surviving samples, including timestamp ties.
        std::size_t keyIndex = 0;
        auto& order = *frame.desktopOrder;
        std::size_t write = 0;
        for (auto event : order)
        {
            if (event.type == Type::Key)
            {
                if (keyboardCaptured || event.index >= frame.keys.size() || hudKey(frame.keys[event.index]))
                    continue;
                event.index = keyIndex++;
            }
            if (keyboardCaptured && event.type == Type::Text) continue;
            if (mouseCaptured && (event.type == Type::MouseMove || event.type == Type::MouseButton ||
                                  event.type == Type::MouseScroll)) continue;
            order[write++] = event;
        }
        order.resize(write);
    }
    if (keyboardCaptured)
    {
        frame.keys.clear();
        frame.text.clear();
        for (std::size_t k = 0; k < Input::KeyboardState::kKeyCount; ++k)
        {
            const auto key = static_cast<Input::KeyCode>(k);
            if (held.keyboard.IsDown(key))
            {
                if (frame.desktopOrder) frame.desktopOrder->push_back({Type::Key, frame.keys.size()});
                frame.keys.push_back({key, false, false, {}, frame.frameTimestampUs, true});
            }
        }
    }
    else std::erase_if(frame.keys, hudKey);

    if (mouseCaptured)
    {
        frame.mouseButtons.clear();
        frame.mouseMoves.clear();
        frame.mouseScrolls.clear();
        for (std::size_t b = 1; b < Input::MouseState::kButtonCount; ++b)
        {
            const auto button = static_cast<Input::MouseButton>(b);
            if (held.mouse.IsButtonDown(button))
            {
                if (frame.desktopOrder)
                    frame.desktopOrder->push_back({Type::MouseButton, frame.mouseButtons.size()});
                frame.mouseButtons.push_back({button, false, 0, 0, 0, frame.frameTimestampUs, true});
            }
        }
    }
    manager.ConsumeFrame(frame);
}
} // namespace SagaSandbox
