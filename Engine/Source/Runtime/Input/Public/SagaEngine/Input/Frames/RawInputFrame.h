// SPDX-License-Identifier: MPL-2.0
#pragma once

/// @file RawInputFrame.h
/// @brief Batch container for all raw platform events in one poll cycle.
///
/// Layer  : Input / Foundation
/// Purpose: IPlatformInputBackend fills one RawInputFrame per PollRawEvents()
///          call. Input devices consume per-device batches. UI hosts may
///          opt into the original order of desktop input events.
///
/// Design notes:
///   - Events are batched, never delivered one at a time. This enables
///     consistent per-frame snapshots and avoids interleaving issues.
///   - Timestamps are in microseconds from the platform clock.
///   - Backend owns no state: it just collects and reports.

#include "SagaEngine/Input/Types/InputTypes.h"
#include <cstdint>
#include <cstring>
#include <optional>
#include <vector>

namespace SagaEngine::Input
{

// Raw Event Structs

struct RawKeyEvent
{
    KeyCode       code;
    bool          pressed;      ///< true = key down, false = key up
    bool          repeat;       ///< true = OS auto-repeat (skip for game input, keep for UI)
    ModifierFlags modifiers;    ///< Active modifiers at event time
    uint64_t      timestampUs;  ///< Platform timestamp in microseconds
    bool          cancelled = false; ///< Synthetic up on ownership loss. Cannot complete a tap.
};

struct RawMouseMoveEvent
{
    int32_t  absX, absY;        ///< Absolute cursor position within window
    int32_t  relX, relY;        ///< Delta since last event (raw input preferred)
    uint64_t timestampUs;
};

struct RawMouseButtonEvent
{
    MouseButton button;
    bool        pressed;
    int32_t     x, y;           ///< Cursor position at click time
    uint8_t     clickCount;     ///< 1 = single, 2 = double
    uint64_t    timestampUs;
    bool        cancelled = false; ///< Synthetic up on ownership loss. Cannot complete a click.
};

struct RawMouseScrollEvent
{
    float    deltaX, deltaY;    ///< positive deltaY = scroll up
    bool     isPrecise;         ///< true if trackpad / high-res scroll
    uint64_t timestampUs;
};

struct RawGamepadButtonEvent
{
    DeviceId      deviceId;
    GamepadButton button;
    bool          pressed;
    uint64_t      timestampUs;
    bool          cancelled = false; ///< Synthetic neutral on ownership loss. Never completes a gesture.
};

struct RawGamepadAxisEvent
{
    DeviceId    deviceId;
    GamepadAxis axis;
    float       value;          ///< Normalized: [-1.0, 1.0] sticks; [0.0, 1.0] triggers
    uint64_t    timestampUs;
    bool        cancelled = false; ///< Synthetic neutral on ownership loss. Never completes a gesture.
};

struct RawGamepadConnectionEvent
{
    DeviceId    deviceId;
    bool        connected;      ///< true = connected, false = disconnected
    uint64_t    timestampUs;
};

enum class TouchPhase : uint8_t { Down, Move, Up, Cancel, CancelAll };

// IDs are opaque. Zero is a valid finger ID. Coordinates and pressure are normalized.
// Window extents allow a captured UI contact to use the same viewport as a mouse.
struct RawTouchEvent
{
    uint64_t surface = 0, finger = 0;
    TouchPhase phase = TouchPhase::Down;
    float x = 0, y = 0, pressure = 0;
    uint64_t timestampUs = 0;
    int32_t windowWidth = 0, windowHeight = 0;
};

/// Single UTF-8 character from OS text input (IME-composed, layout-aware).
struct RawTextEvent
{
    char     utf8[5]{};         ///< null-terminated, max 4 bytes
    uint64_t timestampUs;
};

// Frame Container

struct RawInputFrame
{
    uint32_t frameIndex      = 0;
    uint64_t frameTimestampUs = 0;  ///< Frame start timestamp

    std::vector<RawKeyEvent>              keys;
    std::vector<RawMouseMoveEvent>        mouseMoves;
    std::vector<RawMouseButtonEvent>      mouseButtons;
    std::vector<RawMouseScrollEvent>      mouseScrolls;
    std::vector<RawGamepadButtonEvent>    gamepadButtons;
    std::vector<RawGamepadAxisEvent>      gamepadAxes;
    std::vector<RawGamepadConnectionEvent>gamepadConnections;
    std::vector<RawTextEvent>             text;

    // UI needs the original order even when a click, text and a key share
    // a timestamp. Opt in before polling. Indices refer to the vectors above.
    struct DesktopEvent
    {
        enum class Type : uint8_t { Key, MouseMove, MouseButton, MouseScroll, Text, GamepadButton, GamepadConnection, GamepadAxis, Touch };
        Type type;
        std::size_t index;
    };
    std::optional<std::vector<DesktopEvent>> desktopOrder;

    std::vector<RawTouchEvent> touches;

    void Clear() noexcept
    {
        keys.clear();
        mouseMoves.clear();
        mouseButtons.clear();
        mouseScrolls.clear();
        gamepadButtons.clear();
        gamepadAxes.clear();
        gamepadConnections.clear();
        text.clear();
        touches.clear();
        if (desktopOrder) desktopOrder->clear();
    }

    [[nodiscard]] bool IsEmpty() const noexcept
    {
        return keys.empty()
            && mouseMoves.empty()
            && mouseButtons.empty()
            && mouseScrolls.empty()
            && gamepadButtons.empty()
            && gamepadAxes.empty()
            && gamepadConnections.empty()
            && text.empty() && touches.empty();
    }
};

} // namespace SagaEngine::Input
