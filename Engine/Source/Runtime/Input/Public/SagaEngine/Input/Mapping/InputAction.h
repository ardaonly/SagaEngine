// SPDX-License-Identifier: MPL-2.0
#pragma once

/// @file InputAction.h
/// @brief Action identifiers and chord definitions for input mapping.
///
/// Layer  : Input / Mapping
/// Purpose: Defines the "vocabulary" of gameplay actions and the
///          physical key combinations that trigger them.
///
/// An InputChord is a physical input (key + modifiers, mouse button, gamepad
/// button, or analog axis + threshold). An InputActionId names a gameplay
/// action (MoveForward, Jump, Fire, etc.). InputActionMap binds chords
/// to action IDs.
///
/// Design notes:
///   - InputActionId is strong-typed but project-defined via a config file
///     or enum. The mapping layer treats it as an opaque integer so it
///     doesn't need to know all possible actions at compile time.
///   - InputActionEvent carries both the action ID and its current state
///     (Pressed, Released, Held, Analog). Gameplay reads only this event;
///     it never sees a KeyCode.
///   - Chord matching supports modifier flags so Shift+Space differs from Space.

#include "SagaEngine/Input/Types/InputTypes.h"
#include <cstdint>
#include <variant>

namespace SagaEngine::Input
{

// Action Identity

/// Opaque action identifier. Project defines its own enum and casts to this.
/// E.g.:  enum class GameAction : InputActionId { MoveForward = 1, Jump = 2 };
using InputActionId = uint32_t;
inline constexpr InputActionId kInvalidActionId = 0;

// Action State

enum class ActionState : uint8_t
{
    Pressed  = 0,   ///< Edge: first frame the binding is active
    Held     = 1,   ///< Continuous: binding remains active
    Released = 2,   ///< Edge: first frame the binding goes inactive
    Analog   = 3,   ///< Continuous with a float value (axis, trigger)
};

// Input Chords
/// A chord = one physical input + optional modifier requirement.

enum class TouchButton : uint8_t
{
    Unknown, Contact, Tap, DoubleTap, LongPress, SwipeLeft, SwipeRight, SwipeUp, SwipeDown, COUNT
};
enum class TouchAxis : uint8_t { Unknown, Drag, Pan, Pinch, Rotate, COUNT };

using DigitalControl = std::variant<KeyCode, MouseButton, GamepadButton, TouchButton>;

struct KeyChord
{
    KeyCode       key;
    ModifierFlags modifiers = ModifierFlags::None;

    [[nodiscard]] bool Matches(KeyCode k, ModifierFlags mods) const noexcept
    {
        return key == k && modifiers == mods;
    }
};

struct MouseButtonChord
{
    MouseButton   button;
    ModifierFlags modifiers = ModifierFlags::None;
};

struct GamepadButtonChord
{
    GamepadButton button;
};

struct GamepadAxisChord
{
    GamepadAxis axis;
    float       threshold   = 0.2f;     ///< Dead zone
    float       direction   = 1.f;      ///< +1 or -1 for axis direction binding
};

struct AxisValue
{
    float x = 0.f;
    float y = 0.f;
    [[nodiscard]] float LengthSquared() const noexcept { return x * x + y * y; }
};

struct AxisProcessor
{
    float deadZone = 0.15f;
    float saturation = 1.f;
    float exponent = 1.f;
    bool invertX = false;
    bool invertY = false;

    [[nodiscard]] bool Valid() const noexcept;
    [[nodiscard]] AxisValue Apply(float x, float y = 0.f) const noexcept;
};

// A stick is one radial source. Its components must come from the same pad.
struct GamepadAnalogChord
{
    GamepadAxis x;
    GamepadAxis y = GamepadAxis::Unknown;
    AxisProcessor processor{};
};

struct TouchButtonChord { TouchButton button; };
struct TouchAxisChord { TouchAxis axis; AxisProcessor processor{}; };

/// How far the mouse moved this frame. Motion is two-dimensional, in pixels,
/// with up positive like a stick; Wheel is the scroll wheel's notches, up
/// positive. Unlike a stick there is no dead zone: every pixel counts, and
/// the value is zero again on the next frame the mouse stays still.
enum class MouseAxis : uint8_t { Unknown, Motion, Wheel, COUNT };

struct MouseAxisChord
{
    MouseAxis axis;
    bool invertX = false;
    bool invertY = false;
};

using InputChord = std::variant<
    KeyChord,
    MouseButtonChord,
    GamepadButtonChord,
    GamepadAxisChord,
    GamepadAnalogChord,
    TouchButtonChord,
    TouchAxisChord,
    MouseAxisChord
>;

// Action Event
/// Produced by InputActionMap::Resolve(). Consumed by gameplay only.
/// Gameplay NEVER sees KeyCode, MouseButton, or GamepadButton.

struct InputActionEvent
{
    InputActionId id      = kInvalidActionId;
    ActionState   state   = ActionState::Pressed;
    float         value   = 0.f;   ///< [0,1] for digital, analog for axis
    uint32_t      tick    = 0;     ///< Simulation tick this event belongs to
    float         valueY  = 0.f;   ///< Second component of a two-dimensional action
    bool          cancelled = false; ///< Release caused by revocation, not a physical edge.
};

// Binding Entry

struct InputBinding
{
    InputActionId id;
    InputChord    chord;
    bool          consumeInput = true;  ///< Capture this physical control in lower maps
};

} // namespace SagaEngine::Input
