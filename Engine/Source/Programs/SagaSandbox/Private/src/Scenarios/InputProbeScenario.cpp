// SPDX-License-Identifier: MPL-2.0
/// @file InputProbeScenario.cpp
/// @brief Input pipeline probe scenario implementation.

#include "Scenarios/InputProbeScenario.h"
#include "SagaSandbox/Core/ScenarioRegistry.h"

#include <SagaEngine/Core/Log/Log.h>
#include <SagaEngine/Input/Backends/IPlatformInputBackend.h>
#include <SagaEngine/Input/Devices/KeyboardDevice.h>
#include <SagaEngine/Input/Devices/MouseDevice.h>
#include <SagaEngine/Input/Commands/InputCommandSerializer.h>

namespace SagaSandbox
{

SAGA_SANDBOX_REGISTER_SCENARIO(InputProbeScenario);

static constexpr const char* kTag = "InputProbeScenario";
namespace
{
enum ProbeAction : uint32_t { Jump = 1, Interact, Run, Forward, Back, Left, Right, Confirm, Stick, QuickUse, LongUse };

std::string_view ActionName(SagaEngine::Input::InputActionId id)
{
    static constexpr std::string_view names[] = {
        "", "Jump", "Interact", "Run", "Forward", "Back", "Left", "Right", "Confirm", "Stick", "Quick use", "Long use"
    };
    return id < std::size(names) ? names[id] : std::string_view{};
}
} // namespace

// ─── Lifecycle ────────────────────────────────────────────────────────────────

bool InputProbeScenario::OnInit()
{
    LOG_INFO(kTag, "Initialising input probe…");

    auto backend = SagaEngine::Platform::CreateSDLInputBackend();
    m_inputManager.SetBackend(std::move(backend));

    if (!m_inputManager.Initialize())
    {
        LOG_ERROR(kTag, "InputManager failed to initialise.");
        return false;
    }

    // Register keyboard and mouse devices
    m_inputManager.RegisterDevice(
        SagaEngine::Input::MakeKeyboardDevice(1));
    m_inputManager.RegisterDevice(
        SagaEngine::Input::MakeMouseDevice(2));

    using namespace SagaEngine::Input;
    auto gameplay = std::make_shared<InputActionMap>("Gameplay");
    gameplay->Bind(Jump, KeyChord{KeyCode::Space});
    gameplay->Bind(Jump, GamepadButtonChord{GamepadButton::South});
    gameplay->Bind(Jump, TouchButtonChord{TouchButton::Tap});
    gameplay->Bind(Interact, TouchButtonChord{TouchButton::LongPress});
    gameplay->Bind(Stick, TouchAxisChord{TouchAxis::Drag, {0.f}});
    gameplay->Bind(Interact, KeyChord{KeyCode::E});
    gameplay->Bind(Interact, MouseButtonChord{MouseButton::Left});
    gameplay->Bind(Run, KeyChord{KeyCode::LShift});
    gameplay->Bind(Forward, KeyChord{KeyCode::W});
    gameplay->Bind(Back, KeyChord{KeyCode::S});
    gameplay->Bind(Left, KeyChord{KeyCode::A});
    gameplay->Bind(Right, KeyChord{KeyCode::D});
    gameplay->Bind(Stick, GamepadAnalogChord{GamepadAxis::LeftX, GamepadAxis::LeftY});
    if (!m_inputManager.BindInteraction({QuickUse, InteractionType::Tap, {Interact}, 250}) ||
        !m_inputManager.BindInteraction({LongUse, InteractionType::Hold, {Interact}, 250})) return false;
    m_inputManager.PushActionMap(std::move(gameplay), 0);
    m_debugger.Reset();
    m_sequenceCounter = 0;
    m_ackDelay = 3;
    m_holdAcks = false;
    SetOverlay(0);
    LOG_INFO(kTag, "Input probe ready.");
    return true;
}

void InputProbeScenario::SetOverlay(int mode)
{
    using namespace SagaEngine::Input;
    m_inputManager.RemoveActionMap("Menu");
    m_overlay = mode;
    if (!mode) return;
    auto menu = std::make_shared<InputActionMap>("Menu");
    menu->Bind(Confirm, KeyChord{KeyCode::Space}, mode != 1);
    m_inputManager.PushActionMap(std::move(menu), 100, mode == 3);
}

void InputProbeScenario::OnUpdate(float, uint64_t tick)
{
    using namespace SagaEngine::Input;
    InputTraceScope scope(m_debugger.trace, static_cast<uint32_t>(tick), nullptr, ActionName);
    // Delayed local ACKs keep the probe usable beyond one full command window.
    const auto delay = static_cast<uint32_t>(m_ackDelay);
    if (!m_holdAcks && m_sequenceCounter > delay && m_commandBuffer.GetUnackedCount() > delay)
    {
        const auto ack = m_sequenceCounter - delay;
        m_commandBuffer.AckUpTo(ack);
        scope.Transport(TraceReason::Acknowledged, MakeInputCommand(ack, static_cast<uint32_t>(tick), 0));
    }
    SampleInput(tick);
    for (const auto& cmd : m_commandBuffer.PeekPending())
    {
        const auto bytes = InputCommandSerializer::Serialize(cmd);
        InputCommand decoded{};
        if (InputCommandSerializer::Deserialize(bytes, decoded) != InputCommandSerializer::DeserializeResult::Ok ||
            InputCommandSerializer::Serialize(decoded) != bytes)
        {
            scope.Transport(TraceReason::Retry, cmd);
            break;
        }
        m_commandBuffer.MarkSent(cmd.sequence);
        scope.Transport(TraceReason::Sent, decoded);
    }
}

void InputProbeScenario::SampleInput(uint64_t tick)
{
    m_inputManager.Update(static_cast<uint32_t>(tick));

    const auto& frame = m_inputManager.GetCurrentFrame();

    using namespace SagaEngine::Input;
    auto cmd = MakeInputCommand(m_sequenceCounter + 1, static_cast<uint32_t>(tick), frame.frameTimestampUs);
    if (frame.WasPressed(Jump)) cmd.buttons |= kButtonJump;
    if (frame.WasPressed(QuickUse) || frame.WasPressed(LongUse) || frame.IsHeld(LongUse))
        cmd.buttons |= kButtonInteract;
    if (frame.IsHeld(Run)) cmd.buttons |= kButtonSprint;
    const auto stick = frame.GetVector(Stick);
    const auto useStick = stick.LengthSquared() > frame.move.x * frame.move.x + frame.move.y * frame.move.y;
    cmd.moveX = FixedFromFloat(useStick ? stick.x : frame.move.x);
    cmd.moveY = FixedFromFloat(useStick ? stick.y : frame.move.y);
    cmd.lookX = SagaEngine::Input::FixedFromFloat(frame.look.x);
    cmd.lookY = SagaEngine::Input::FixedFromFloat(frame.look.y);
    const bool full = m_commandBuffer.IsFull();
    if (auto* trace = InputTraceScope::Current())
        trace->Command(full ? TraceReason::Full : TraceReason::Queued, cmd);
    if (full) return;
    ++m_sequenceCounter;

    m_commandBuffer.PushLocal(cmd);
}

void InputProbeScenario::OnShutdown()
{
    m_inputManager.Shutdown();
    m_commandBuffer.Reset();
    m_inputManager.RemoveActionMap("Menu");
    m_inputManager.RemoveActionMap("Gameplay");
    m_debugger.Reset();
    LOG_INFO(kTag, "Input probe shut down.");
}

// ─── Debug UI ─────────────────────────────────────────────────────────────────

void InputProbeScenario::OnRenderDebugUI()
{
    using namespace SagaEngine::Input;
    if (ImGui::Begin("Input Probe"))
    {
        int mode = m_overlay;
        if (ImGui::Combo("Menu layer", &mode, "Off\0Share Space\0Consume Space\0Exclusive\0")) SetOverlay(mode);
        ImGui::TextDisabled("Space = Jump / Confirm   Shift = Run");
        ImGui::TextDisabled("Touch: tap to jump, drag to move, long press to interact");
        ImGui::TextDisabled("E or LMB = Quick use (tap) / Long use (hold 250 ms)");
        const auto& frame = m_inputManager.GetCurrentFrame();
        const auto& state = m_inputManager.GetMergedState();
        size_t held = 0;
        for (size_t key = 1; key < KeyboardState::kKeyCount; ++key)
            if (state.keyboard.IsDown(static_cast<KeyCode>(key))) ++held;
        ImGui::Text("Keyboard %zu down    Mouse %d, %d    Gamepad %s",
                    held, state.mouse.absX, state.mouse.absY,
                    state.gamepad.connected ? "connected" : "offline");
        ImGui::Text("Move %.2f, %.2f    Look %.2f, %.2f    Scroll %.2f",
                    frame.move.x, frame.move.y, frame.look.x, frame.look.y, frame.scroll);
        ImGui::SeparatorText("Resolved actions");
        if (frame.actions.empty()) ImGui::TextDisabled("No active actions");
        for (const auto& e : frame.actions)
        {
            const auto name = ActionName(e.id);
            ImGui::Text("#%u %.*s   %s   %.2f, %.2f", e.id, static_cast<int>(name.size()), name.data(),
                e.state == ActionState::Held ? "Held" : e.state == ActionState::Pressed ? "Pressed" :
                e.state == ActionState::Released ? "Released" : "Analog", e.value, e.valueY);
        }
        ImGui::SeparatorText("Local command loopback");
        ImGui::SliderInt("ACK delay (ticks)", &m_ackDelay, 0, 120);
        ImGui::Checkbox("Withhold ACKs", &m_holdAcks);
        ImGui::Text("Sequence %u    Pending %zu    Unacked %zu / %zu", m_sequenceCounter,
            m_commandBuffer.GetPendingCount(), m_commandBuffer.GetUnackedCount(), kMaxUnackedCommands);
        if (m_commandBuffer.IsFull()) ImGui::TextUnformatted("Queue full. Release ACKs to drain.");
    }
    ImGui::End();
    m_debugger.Draw("Input Debugger");
}

} // namespace SagaSandbox
