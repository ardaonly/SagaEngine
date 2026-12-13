// SPDX-License-Identifier: MPL-2.0
#include "SagaSandbox/UI/DebugInput.h"
#include "SagaSandbox/Core/SandboxInput.h"
#include "SagaSandbox/UI/DebugHud.h"
#include <SagaEngine/Input/Frames/OrderedInputEvents.h>
#include <SagaEngine/Platform/IWindow.h>
#include <imgui.h>

namespace SagaSandbox
{
namespace
{
using Key = SagaEngine::Input::KeyCode;

ImGuiKey DebugKey(Key code)
{
    const auto offset = [code](Key base) { return static_cast<int>(code) - static_cast<int>(base); };
    if (code >= Key::A && code <= Key::Z) return static_cast<ImGuiKey>(ImGuiKey_A + offset(Key::A));
    if (code >= Key::Num0 && code <= Key::Num9)
        return static_cast<ImGuiKey>(ImGuiKey_0 + offset(Key::Num0));
    switch (code)
    {
    case Key::Tab: return ImGuiKey_Tab;
    case Key::Escape: return ImGuiKey_Escape;
    case Key::Space: return ImGuiKey_Space;
    case Key::Enter: return ImGuiKey_Enter;
    case Key::NumPadEnter: return ImGuiKey_KeypadEnter;
    case Key::Left: return ImGuiKey_LeftArrow;
    case Key::Right: return ImGuiKey_RightArrow;
    case Key::Up: return ImGuiKey_UpArrow;
    case Key::Down: return ImGuiKey_DownArrow;
    case Key::Home: return ImGuiKey_Home;
    case Key::End: return ImGuiKey_End;
    case Key::PageUp: return ImGuiKey_PageUp;
    case Key::PageDown: return ImGuiKey_PageDown;
    case Key::Backspace: return ImGuiKey_Backspace;
    case Key::Delete: return ImGuiKey_Delete;
    case Key::Insert: return ImGuiKey_Insert;
    case Key::LCtrl: case Key::RCtrl: return ImGuiMod_Ctrl;
    case Key::LShift: case Key::RShift: return ImGuiMod_Shift;
    case Key::LAlt: case Key::RAlt: return ImGuiMod_Alt;
    case Key::LMeta: case Key::RMeta: return ImGuiMod_Super;
    default: return ImGuiKey_None;
    }
}

void FeedDebugInput(ImGuiIO& io, const SagaEngine::Input::RawInputFrame& frame)
{
    using Type = SagaEngine::Input::RawInputFrame::DesktopEvent::Type;
    SagaEngine::Input::VisitOrderedInputEvents(frame, [&](Type type, std::size_t index)
    {
        switch (type)
        {
        case Type::MouseMove:
        {
            const auto& move = frame.mouseMoves[index];
            io.AddMousePosEvent(static_cast<float>(move.absX), static_cast<float>(move.absY));
            break;
        }
        case Type::MouseButton:
        {
            const auto& button = frame.mouseButtons[index];
            const int slot = static_cast<int>(button.button) - 1;
            if (slot < 0 || slot >= ImGuiMouseButton_COUNT) break;
            io.AddMousePosEvent(static_cast<float>(button.x), static_cast<float>(button.y));
            io.AddMouseButtonEvent(slot, button.pressed);
            break;
        }
        case Type::MouseScroll:
            io.AddMouseWheelEvent(frame.mouseScrolls[index].deltaX, frame.mouseScrolls[index].deltaY);
            break;
        case Type::Key:
        {
            const auto& key = frame.keys[index];
            const auto translated = DebugKey(key.code);
            if (translated != ImGuiKey_None && !key.repeat) io.AddKeyEvent(translated, key.pressed);
            break;
        }
        case Type::Text:
            io.AddInputCharactersUTF8(frame.text[index].utf8);
            break;
        default: break;
        }
    });
}
} // namespace

void BeginDebugFrame(SandboxInput& input, DebugHud& hud, const Saga::WindowMetrics& metrics,
                     float dt, bool focused)
{
    auto& io = ImGui::GetIO();
    io.DisplaySize = ImVec2(static_cast<float>(metrics.width), static_cast<float>(metrics.height));
    io.DisplayFramebufferScale = ImVec2(metrics.ScaleX(), metrics.ScaleY());
    io.DeltaTime = dt > 0.f ? dt : 1.f / 60.f;

    if (focused)
        for (const auto& key : input.frame.keys)
            if (key.code == Key::F1 && key.pressed && !key.repeat) hud.CycleMode();

    const bool interactive = focused && hud.GetMode() == DebugHud::Mode::Expanded;
    if (interactive)
    {
        io.AddFocusEvent(true);
        FeedDebugInput(io, input.frame);
    }
    else
    {
        // Drop deferred releases and navigation when a panel vanishes or focus changes.
        io.ClearEventsQueue();
        io.AddFocusEvent(false);
    }
    ImGui::NewFrame();
    input.mouseCaptured = interactive && io.WantCaptureMouse;
    input.debugText = interactive && io.WantTextInput;
    input.keyboardCaptured = interactive && (io.WantCaptureKeyboard || input.debugText);
}
} // namespace SagaSandbox
