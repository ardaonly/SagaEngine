// SPDX-License-Identifier: MPL-2.0
/// @file SandboxHost.h
/// @brief The central host application for all sandbox scenarios.
///
/// Layer  : Sandbox / Core
/// Purpose: SandboxHost is the single coherent entry point for the entire
///          sandbox product. It inherits from Application (engine core),
///          owns the ScenarioManager and DebugHud, and drives the main loop.
///
/// Architecture invariant:
///   SandboxHost is the ONLY class in the Sandbox layer that touches
///   Application, ScenarioManager, DebugHud, and the render backend
///   simultaneously. All four live here and nowhere else.
///
/// UI separation:
///   - SandboxHost initialises ImGui exclusively for sandbox use.
///   - Scenarios own in-game UI contexts. Qt belongs to the editor.
///   - ImGui context is destroyed on SandboxHost::OnShutdown.
///
/// MMO readiness:
///   SandboxHost can run in "headless" mode (no window, no ImGui) for
///   server-side scenario testing (PredictionStress, NetworkReplication).
///   Set SandboxConfig::headless = true before calling Run().

#pragma once

#include "SagaSandbox/Core/ScenarioManager.h"
#include "SagaSandbox/Core/SandboxInput.h"
#include "SagaSandbox/Core/SandboxConfig.h"
#include <SagaEngine/Core/Application/Application.h>
#include <SagaEngine/Platform/IWindow.h>
#include <SagaEngine/Render/Backend/IRenderBackend.h>
#include <memory>
#include <string>

namespace SagaSandbox
{

class DebugHud;
class SandboxImGuiOverlayAdapter;

// ─── SandboxHost ──────────────────────────────────────────────────────────────

/// Main host application. One instance per process, never shared.
class SandboxHost final : public Saga::Application
{
public:
    /// @param config   Runtime configuration (scenario id, headless mode, etc.)
    explicit SandboxHost(SandboxConfig config);
    ~SandboxHost() override;

    SandboxHost(const SandboxHost&)            = delete;
    SandboxHost& operator=(const SandboxHost&) = delete;

    // ── Application interface ─────────────────────────────────────────────────

    void OnInit()                override;
    void OnUpdate()              override;
    void OnShutdown()            override;

    // ── Public API ────────────────────────────────────────────────────────────

    /// Switch the active scenario at the next Update boundary.
    void SwitchScenario(std::string_view id);

    /// Request a clean shutdown of the sandbox (stops the main loop).
    void RequestExit();

    [[nodiscard]] const SandboxConfig&    GetConfig()          const noexcept { return m_config; }
    [[nodiscard]] const ScenarioManager&  GetScenarioManager() const noexcept { return m_scenarioManager; }

private:
    // ── Internal helpers ──────────────────────────────────────────────────────

    /// Initialise ImGui backend for the current platform window.
    void InitImGui();

    /// Tear down ImGui backend.
    void ShutdownImGui();

    /// Draw the HUD after scene and game UI submission.
    void RenderImGui(float dt);

    /// Initialise the Diligent render backend from the current IWindow.
    /// Delegates OS-native handle extraction to IWindow::GetOSNativeHandle().
    /// Returns false if the backend could not be created (no GPU, headless, etc.).
    bool InitRenderBackend();

    /// Shutdown the Diligent render backend (idempotent).
    void ShutdownRenderBackend();

    /// Update the window title with FPS / frame-time stats.
    void UpdateFPSTitle(float dt);

    /// Keys 1 to 4 switch the render quality preset from Low to Ultra.
    void PollQualityKeys();
    [[nodiscard]] static const char* QualityName(
        SagaEngine::Render::Quality::RenderQualityPreset preset) noexcept;

    // ── State ─────────────────────────────────────────────────────────────────

    SandboxConfig              m_config;
    ScenarioManager            m_scenarioManager;
    std::unique_ptr<DebugHud>  m_debugHud;
    std::unique_ptr<SandboxImGuiOverlayAdapter> m_imguiOverlayAdapter;

    /// GPU backend. Created in OnInit when headless == false.
    /// Null until InitRenderBackend succeeds. Scenarios may query this
    /// through the public backend factory/status API but do NOT own it or
    /// shut it down; that is SandboxHost's job exclusively.
    bool m_windowFocused = true;
    bool m_focusLost = false;
    bool m_inputFocused = true;
    Saga::WindowMetrics m_metrics;
    std::unique_ptr<SagaEngine::Render::Backend::IRenderBackend> m_renderBackend;

    uint64_t                   m_tickCounter    = 0;
    float                      m_fpsAccumulator = 0.0f;
    int                        m_fpsFrameCount  = 0;
    SandboxInput               m_input;
    bool                       m_imguiReady     = false;
    bool                       m_imguiGpuReady  = false;
};

} // namespace SagaSandbox
