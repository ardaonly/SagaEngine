// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "SagaEngine/Input/Types/InputTypes.h"
#include <RmlUi/Core/Input.h>

namespace SagaEngine::UI::Backends
{
namespace SagaInput = ::SagaEngine::Input;
[[nodiscard]] inline int ToRmlModifiers(SagaInput::ModifierFlags modifiers) noexcept
{
    int result = 0;
    if (SagaInput::HasModifier(modifiers, SagaInput::ModifierFlags::Ctrl))
    {
        result |= Rml::Input::KM_CTRL;
    }
    if (SagaInput::HasModifier(modifiers, SagaInput::ModifierFlags::Shift))
    {
        result |= Rml::Input::KM_SHIFT;
    }
    if (SagaInput::HasModifier(modifiers, SagaInput::ModifierFlags::Alt))
    {
        result |= Rml::Input::KM_ALT;
    }
    if (SagaInput::HasModifier(modifiers, SagaInput::ModifierFlags::Meta))
    {
        result |= Rml::Input::KM_META;
    }
    return result;
}

[[nodiscard]] inline int ToRmlMouseButton(SagaInput::MouseButton button) noexcept
{
    switch (button)
    {
    case SagaInput::MouseButton::Left:
        return 0;
    case SagaInput::MouseButton::Right:
        return 1;
    case SagaInput::MouseButton::Middle:
        return 2;
    default:
        return -1;
    }
}

[[nodiscard]] inline Rml::Input::KeyIdentifier ToRmlKey(
    SagaInput::KeyCode key) noexcept
{
    using SagaInput::KeyCode;
    switch (key)
    {
    case KeyCode::A: return Rml::Input::KI_A;
    case KeyCode::B: return Rml::Input::KI_B;
    case KeyCode::C: return Rml::Input::KI_C;
    case KeyCode::D: return Rml::Input::KI_D;
    case KeyCode::E: return Rml::Input::KI_E;
    case KeyCode::F: return Rml::Input::KI_F;
    case KeyCode::G: return Rml::Input::KI_G;
    case KeyCode::H: return Rml::Input::KI_H;
    case KeyCode::I: return Rml::Input::KI_I;
    case KeyCode::J: return Rml::Input::KI_J;
    case KeyCode::K: return Rml::Input::KI_K;
    case KeyCode::L: return Rml::Input::KI_L;
    case KeyCode::M: return Rml::Input::KI_M;
    case KeyCode::N: return Rml::Input::KI_N;
    case KeyCode::O: return Rml::Input::KI_O;
    case KeyCode::P: return Rml::Input::KI_P;
    case KeyCode::Q: return Rml::Input::KI_Q;
    case KeyCode::R: return Rml::Input::KI_R;
    case KeyCode::S: return Rml::Input::KI_S;
    case KeyCode::T: return Rml::Input::KI_T;
    case KeyCode::U: return Rml::Input::KI_U;
    case KeyCode::V: return Rml::Input::KI_V;
    case KeyCode::W: return Rml::Input::KI_W;
    case KeyCode::X: return Rml::Input::KI_X;
    case KeyCode::Y: return Rml::Input::KI_Y;
    case KeyCode::Z: return Rml::Input::KI_Z;
    case KeyCode::Num0: return Rml::Input::KI_0;
    case KeyCode::Num1: return Rml::Input::KI_1;
    case KeyCode::Num2: return Rml::Input::KI_2;
    case KeyCode::Num3: return Rml::Input::KI_3;
    case KeyCode::Num4: return Rml::Input::KI_4;
    case KeyCode::Num5: return Rml::Input::KI_5;
    case KeyCode::Num6: return Rml::Input::KI_6;
    case KeyCode::Num7: return Rml::Input::KI_7;
    case KeyCode::Num8: return Rml::Input::KI_8;
    case KeyCode::Num9: return Rml::Input::KI_9;
    case KeyCode::LShift: return Rml::Input::KI_LSHIFT;
    case KeyCode::RShift: return Rml::Input::KI_RSHIFT;
    case KeyCode::LCtrl: return Rml::Input::KI_LCONTROL;
    case KeyCode::RCtrl: return Rml::Input::KI_RCONTROL;
    case KeyCode::LAlt: return Rml::Input::KI_LMENU;
    case KeyCode::RAlt: return Rml::Input::KI_RMENU;
    case KeyCode::LMeta: return Rml::Input::KI_LWIN;
    case KeyCode::RMeta: return Rml::Input::KI_RWIN;
    case KeyCode::CapsLock: return Rml::Input::KI_CAPITAL;
    case KeyCode::NumLock: return Rml::Input::KI_NUMLOCK;
    case KeyCode::ScrollLock: return Rml::Input::KI_SCROLL;
    case KeyCode::Escape: return Rml::Input::KI_ESCAPE;
    case KeyCode::Enter: return Rml::Input::KI_RETURN;
    case KeyCode::Backspace: return Rml::Input::KI_BACK;
    case KeyCode::Tab: return Rml::Input::KI_TAB;
    case KeyCode::Space: return Rml::Input::KI_SPACE;
    case KeyCode::Delete: return Rml::Input::KI_DELETE;
    case KeyCode::Insert: return Rml::Input::KI_INSERT;
    case KeyCode::Home: return Rml::Input::KI_HOME;
    case KeyCode::End: return Rml::Input::KI_END;
    case KeyCode::PageUp: return Rml::Input::KI_PRIOR;
    case KeyCode::PageDown: return Rml::Input::KI_NEXT;
    case KeyCode::Left: return Rml::Input::KI_LEFT;
    case KeyCode::Right: return Rml::Input::KI_RIGHT;
    case KeyCode::Up: return Rml::Input::KI_UP;
    case KeyCode::Down: return Rml::Input::KI_DOWN;
    case KeyCode::F1: return Rml::Input::KI_F1;
    case KeyCode::F2: return Rml::Input::KI_F2;
    case KeyCode::F3: return Rml::Input::KI_F3;
    case KeyCode::F4: return Rml::Input::KI_F4;
    case KeyCode::F5: return Rml::Input::KI_F5;
    case KeyCode::F6: return Rml::Input::KI_F6;
    case KeyCode::F7: return Rml::Input::KI_F7;
    case KeyCode::F8: return Rml::Input::KI_F8;
    case KeyCode::F9: return Rml::Input::KI_F9;
    case KeyCode::F10: return Rml::Input::KI_F10;
    case KeyCode::F11: return Rml::Input::KI_F11;
    case KeyCode::F12: return Rml::Input::KI_F12;
    default:
        return Rml::Input::KI_UNKNOWN;
    }
}

} // namespace SagaEngine::UI::Backends
