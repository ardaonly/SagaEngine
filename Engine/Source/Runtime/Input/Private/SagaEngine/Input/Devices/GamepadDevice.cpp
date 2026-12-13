// SPDX-License-Identifier: MPL-2.0
/// @file GamepadDevice.cpp

#include "SagaEngine/Input/Devices/GamepadDevice.h"
#include "SagaEngine/Input/Frames/OrderedInputEvents.h"

namespace SagaEngine::Input
{

GamepadDevice::GamepadDevice(DeviceId id)
    : m_id(id)
{
    m_state.deviceType       = DeviceType::Gamepad;
    m_state.deviceId         = id;
    m_state.gamepad.deviceId = id;
    m_state.gamepad.connected= false;
}

DeviceType       GamepadDevice::GetType()     const noexcept { return DeviceType::Gamepad; }
DeviceId         GamepadDevice::GetId()       const noexcept { return m_id; }
std::string_view GamepadDevice::GetName()     const noexcept { return "Gamepad"; }
bool             GamepadDevice::IsConnected() const noexcept { return m_state.gamepad.connected; }

void GamepadDevice::BeginFrame() noexcept
{
    m_state.FlipFrame();
}

void GamepadDevice::ConsumeFrame(const RawInputFrame& frame)
{
    m_state.lastUpdateUs = frame.frameTimestampUs;

    // Reconnecting a device in the same poll must not revive earlier buttons.
    using Type = RawInputFrame::DesktopEvent::Type;
    auto& pad = m_state.gamepad;
    VisitOrderedInputEvents(frame, [&](Type type, size_t index)
    {
        if (type == Type::GamepadConnection)
        {
            const auto& link = frame.gamepadConnections.at(index);
            if (link.deviceId != m_id) return;
            pad.connected = link.connected;
            if (!link.connected) pad.Clear();
        }
        else if (pad.connected && type == Type::GamepadButton)
        {
            const auto& button = frame.gamepadButtons.at(index);
            if (button.deviceId == m_id) pad.SetButtonDown(button.button, button.pressed);
        }
        else if (pad.connected && type == Type::GamepadAxis)
        {
            const auto& axis = frame.gamepadAxes.at(index);
            if (axis.deviceId == m_id) pad.SetAxis(axis.axis, axis.value);
        }
    });
}

const InputState& GamepadDevice::GetState() const noexcept
{
    return m_state;
}

// ─── Factory ─────────────────────────────────────────────────────────────────

std::unique_ptr<GamepadDevice> MakeGamepadDevice(DeviceId id)
{
    return std::make_unique<GamepadDevice>(id);
}

} // namespace SagaEngine::Input
