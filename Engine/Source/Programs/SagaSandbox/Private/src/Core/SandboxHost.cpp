// SPDX-License-Identifier: MPL-2.0
/// @file SandboxHost.cpp
/// @brief Main host application implementation.
///
/// Render backend integration:
///   OnInit   -> InitRenderBackend() creates the configured render backend,
///              passes it to ScenarioManager via ScenarioContext.
///   OnUpdate → BeginFrame → scenario PrepareRender → Submit → EndFrame.
///   OnShutdown → ScenarioManager.Shutdown → ShutdownRenderBackend().
///
///   Scenarios own their meshes and materials. SandboxHost owns the backend
///   lifetime and the frame-level Begin/End/Submit cycle.

#include "SagaSandbox/Core/SandboxHost.h"
#include "SagaSandbox/UI/DebugHud.h"
#include "SagaSandbox/UI/SwissTechnical.h"
#include <filesystem>
#include "SagaSandbox/UI/SandboxImGuiOverlayAdapter.h"
#include "SagaSandbox/Core/ScenarioRegistry.h"
#include <SagaEngine/Core/Log/Log.h>
#include <SagaEngine/Core/Time/Time.h>
#include <SagaEngine/Render/Backend/RenderBackendFactory.h>
#include <SagaEngine/Render/Scene/Camera.h>
#include <SagaEngine/Render/Scene/RenderEnvironmentPresets.h>
#include <SagaEngine/Render/Scene/RenderView.h>

#include <imgui.h>
#include "SagaSandbox/UI/DebugInput.h"
#include <chrono>
#include <thread>

#include <cstdio>
#include <string>

namespace SagaSandbox
{

namespace RB = SagaEngine::Render::Backend;

static constexpr const char* kTag = "SandboxHost";

[[nodiscard]] bool IsRenderBackendReady(const RB::IRenderBackend* backend) noexcept
{
    return backend && RB::GetRenderBackendStatus(*backend).initialized;
}

// ─── Construction ─────────────────────────────────────────────────────────────

SandboxHost::SandboxHost(SandboxConfig config)
    : Application(config.windowTitle, /*highDPI=*/true)
    , m_config(std::move(config))
{
}

SandboxHost::~SandboxHost() = default;

// ─── Application interface ────────────────────────────────────────────────────

void SandboxHost::OnInit()
{
    LOG_INFO(kTag, "SandboxHost initialising…");

    // ── 1. Register all self-registering scenarios ────────────────────────────
    ScenarioRegistry::RegisterAll(m_scenarioManager);
    LOG_INFO(kTag, "%zu scenario(s) registered.", m_scenarioManager.GetAllDescriptors().size());

    // ── 2. Initialise render backend (skip in headless mode) ──────────────────
    if (!m_config.headless)
    {
        if (!InitRenderBackend())
        {
            LOG_WARN(kTag, "Render backend unavailable — running without GPU.");
        }
    }

    // ── 3. Publish render backend to ScenarioManager ─────────────────────────
    ScenarioContext ctx{};
    ctx.renderBackend = m_renderBackend.get();  // null if headless or init failed
    ctx.requestClose  = [this]() { RequestClose(); };
    ctx.vsync = m_config.vsync;
    if (!m_config.headless)
    {
        m_input.platform = SagaEngine::Platform::CreateSDLInputBackend();
        if (!m_input.platform || !m_input.platform->Initialize())
        {
            LOG_ERROR(kTag, "Could not initialize Sandbox input.");
            m_input.platform.reset();
            RequestClose();
            return;
        }
        ctx.input = &m_input;
        ctx.metrics = &m_metrics;
        ctx.inputFocused = &m_inputFocused;
        if (auto* window = GetWindow())
            window->SetOnFocusChanged([this](bool focused)
            {
                m_windowFocused = focused;
                if (!focused) m_focusLost = true;
            });
    }
    m_scenarioManager.SetContext(ctx);

    // ── 4. Initialise ImGui (skip in headless mode) ───────────────────────────
    // ImGui frame ticking is enabled only when the generic overlay renderer is
    // available. The context may still exist without GPU so shutdown stays
    // uniform, but no draw data is produced in GPU-less mode.
    if (!m_config.headless)
    {
        InitImGui();
        m_debugHud = std::make_unique<DebugHud>(m_scenarioManager);
        m_debugHud->Init();
        m_debugHud->SetVisible(m_config.showHudOnStart);
        m_debugHud->SetFpsOverlayVisible(m_config.showFpsOverlay);
    }

    // ── 5. Start the initial scenario (may be empty) ──────────────────────────
    if (!m_scenarioManager.Init(m_config.initialScenarioId))
    {
        LOG_ERROR(kTag, "Initial scenario '%s' failed to start.",
                  m_config.initialScenarioId.c_str());
        RequestClose();
        return;
    }

    LOG_INFO(kTag, "SandboxHost ready.");
}

void SandboxHost::OnUpdate()
{
    const float dt = SagaEngine::Core::Time::GetDeltaTime();
    m_tickCounter++;

    if (!m_config.headless && GetWindow())
    {
        const auto next = GetWindow()->GetMetrics();
        if (m_renderBackend && next.Drawable() &&
            (m_metrics.pixelWidth != next.pixelWidth || m_metrics.pixelHeight != next.pixelHeight))
            m_renderBackend->OnResize(next.pixelWidth, next.pixelHeight);
        m_metrics = next;
    }
    const bool drawable = m_metrics.Drawable() && IsRenderBackendReady(m_renderBackend.get());

    // ── GPU frame begin ───────────────────────────────────────────────────────
    if (drawable)
        m_renderBackend->BeginFrame();

    // ── Scenarios ─────────────────────────────────────────────────────────────
    m_inputFocused = m_windowFocused && !m_focusLost;
    m_focusLost = false;
    const bool debugFrame = drawable && m_imguiReady && m_imguiGpuReady && m_debugHud;
    if (m_input.platform)
    {
        const bool active = m_inputFocused && drawable && !m_scenarioManager.IsSwitchPending();
        m_input.Poll(static_cast<std::uint32_t>(m_tickCounter), active);
        if (debugFrame)
            BeginDebugFrame(m_input, *m_debugHud, m_metrics, dt, m_inputFocused);
        else if (m_imguiReady)
        {
            auto& io = ImGui::GetIO();
            io.ClearEventsQueue();
            io.ClearInputMouse();
            io.ClearInputKeys();
        }
        if (!active) m_input.keyboardCaptured = m_input.mouseCaptured = true;
    }
    if (debugFrame)
        PollQualityKeys();
    m_scenarioManager.Update(dt, m_tickCounter);
    if (m_input.platform)
        m_input.platform->SetTextInputEnabled(m_inputFocused && drawable &&
                                             (m_input.debugText || m_input.runtimeText));

    // ── Scenario-driven render submission ────────────────────────────────────
    if (drawable)
    {
        SagaEngine::Render::Scene::Camera     cam{};
        SagaEngine::Render::Scene::RenderView view{};
        // Scenarios start from the game's look and may override any of it.
        view.environment = SagaEngine::Render::Scene::MakeOutdoorEnvironment();
        view.frameSeconds = dt;
        m_scenarioManager.PrepareRender(cam, view);
        // A scenario without a sun still shows its shapes, as in the editor.
        SagaEngine::Render::Scene::ApplyPreviewSunIfUnlit(view.lighting);
        if (view.debugDraw && !view.debugFont && m_imguiOverlayAdapter)
            view.debugFont = m_imguiOverlayAdapter->GetDebugFont();
        m_renderBackend->Submit(cam, view);
        m_scenarioManager.RenderGameUI(m_metrics.pixelWidth, m_metrics.pixelHeight);
    }

    // ── ImGui overlay (rendered after scene, before Present) ───────────────
    if (debugFrame)
        RenderImGui(dt);

    // ── GPU frame end ─────────────────────────────────────────────────────────
    if (drawable)
        m_renderBackend->EndFrame();

    // ── FPS in title bar ──────────────────────────────────────────────────────
    if (!m_config.headless)
        UpdateFPSTitle(dt);

    // Without a GPU swapchain there is no vsync-backed Present() to pace the
    // loop. Keep fallback/no-GPU mode from busy-spinning at millions of FPS.
    if (!m_config.headless && !drawable)
        std::this_thread::sleep_for(std::chrono::milliseconds(16));
}

void SandboxHost::OnShutdown()
{
    LOG_INFO(kTag, "SandboxHost shutting down…");

    if (auto* window = GetWindow()) window->SetOnFocusChanged({});
    m_scenarioManager.Shutdown();
    if (m_input.platform)
    {
        m_input.platform->Shutdown();
        m_input.platform.reset();
    }

    if (!m_config.headless && m_imguiReady)
    {
        if (m_debugHud) { m_debugHud->Shutdown(); m_debugHud.reset(); }
        ShutdownImGui();
    }

    // Backend shuts down AFTER ImGui because the sandbox overlay adapter owns
    // backend overlay textures for the ImGui font atlas.
    ShutdownRenderBackend();

    LOG_INFO(kTag, "SandboxHost shutdown complete.");
}

// ─── Public API ───────────────────────────────────────────────────────────────

void SandboxHost::SwitchScenario(std::string_view id)
{
    m_scenarioManager.RequestSwitch(id);
}

void SandboxHost::RequestExit()
{
    RequestClose();
}

// ─── Render backend helpers ──────────────────────────────────────────────────

bool SandboxHost::InitRenderBackend()
{
    auto* window = GetWindow();
    if (!window)
    {
        LOG_ERROR(kTag, "No IWindow available for render backend init.");
        return false;
    }

    // ── Extract the OS-native handle via the platform layer ──────────────────
    void* nativeHandle = window->GetOSNativeHandle();
    if (!nativeHandle)
    {
        LOG_ERROR(kTag, "Could not obtain OS-native window handle.");
        return false;
    }

    // ── Create + initialize the backend ───────────────────────────────────────
    m_renderBackend = RB::CreateRenderBackend(m_config.renderBackend);

    RB::SwapchainDesc scDesc{};
    scDesc.nativeWindow = nativeHandle;
    m_metrics = window->GetMetrics();
    scDesc.width        = m_metrics.pixelWidth;
    scDesc.height       = m_metrics.pixelHeight;
    scDesc.vsync = m_config.vsync;
    scDesc.hdr          = false;

    if (!m_renderBackend->Initialize(scDesc))
    {
        LOG_WARN(kTag, "DiligentRenderBackend::Initialize failed.");
        m_renderBackend.reset();
        return false;
    }

    const auto status = RB::GetRenderBackendStatus(*m_renderBackend);
    LOG_INFO(kTag, "Render backend ready: %s (frame %llu)",
             std::string(RB::ToString(status.selectedAPI)).c_str(),
             static_cast<unsigned long long>(status.frameIndex));

    // ── Tell the window that the RHI owns presentation ───────────────────────
    // SDL_UpdateWindowSurface conflicts with the D3D12/Vulkan swap chain;
    // skipping it prevents an immediate crash on the first Present().
    window->SetRHIOwnsPresent(true);

    return true;
}

void SandboxHost::ShutdownRenderBackend()
{
    if (m_renderBackend)
    {
        m_renderBackend->Shutdown();
        m_renderBackend.reset();
        LOG_INFO(kTag, "Render backend shut down.");
    }
}

void SandboxHost::UpdateFPSTitle(float dt)
{
    if (m_config.fpsInTitleInterval <= 0) return;

    m_fpsAccumulator += dt;
    m_fpsFrameCount++;

    if (m_fpsFrameCount >= m_config.fpsInTitleInterval)
    {
        const float avgDt  = m_fpsAccumulator / static_cast<float>(m_fpsFrameCount);
        const float avgFps = (avgDt > 0.0f) ? (1.0f / avgDt) : 0.0f;

        char title[256];
        if (IsRenderBackendReady(m_renderBackend.get()))
        {
            const auto status = RB::GetRenderBackendStatus(*m_renderBackend);
            std::snprintf(title, sizeof(title),
                          "%s | %.1f FPS (%.2f ms) | %s | %s quality (1-4) | frame %llu",
                          m_config.windowTitle.c_str(),
                          avgFps, avgDt * 1000.0f,
                          std::string(RB::ToString(status.selectedAPI)).c_str(),
                          QualityName(m_renderBackend->QualityReport().applied.preset),
                          static_cast<unsigned long long>(status.frameIndex));
        }
        else
        {
            std::snprintf(title, sizeof(title),
                          "%s | %.1f FPS (%.2f ms) | no GPU",
                          m_config.windowTitle.c_str(),
                          avgFps, avgDt * 1000.0f);
        }

        GetWindow()->SetTitle(title);

        m_fpsAccumulator = 0.0f;
        m_fpsFrameCount  = 0;
    }
}

// ─── Render quality ───────────────────────────────────────────────────────────

const char* SandboxHost::QualityName(SagaEngine::Render::Quality::RenderQualityPreset preset) noexcept
{
    using Preset = SagaEngine::Render::Quality::RenderQualityPreset;
    switch (preset)
    {
    case Preset::Low:    return "Low";
    case Preset::Medium: return "Medium";
    case Preset::High:   return "High";
    case Preset::Ultra:  return "Ultra";
    }
    return "Unknown";
}

void SandboxHost::PollQualityKeys()
{
    // Keys 1 to 4 pick Low, Medium, High and Ultra. They arrive through the
    // debug frame, so they follow Sandbox input focus, and a text field that
    // has the keyboard keeps them.
    if (ImGui::GetIO().WantCaptureKeyboard) return;
    using Preset = SagaEngine::Render::Quality::RenderQualityPreset;
    static constexpr ImGuiKey kKeys[] = {ImGuiKey_1, ImGuiKey_2, ImGuiKey_3, ImGuiKey_4};
    static constexpr Preset kPresets[] = {Preset::Low, Preset::Medium, Preset::High, Preset::Ultra};
    for (std::size_t index = 0; index < 4; ++index)
    {
        if (!ImGui::IsKeyPressed(kKeys[index], /*repeat=*/false))
            continue;
        m_renderBackend->SetQualitySettings(
            SagaEngine::Render::Quality::MakeRenderQualitySettings(kPresets[index]));
        LOG_INFO(kTag, "Render quality: %s", QualityName(kPresets[index]));
        return;
    }
}

// ─── ImGui helpers ────────────────────────────────────────────────────────────

void SandboxHost::InitImGui()
{
    IMGUI_CHECKVERSION();
    ImGui::CreateContext();

    ImGuiIO& io = ImGui::GetIO();
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    io.ConfigFlags |= ImGuiConfigFlags_DockingEnable;

    Swiss::Apply();
    // Bake once before the adapter uploads the atlas. Keep the default fallback
    // for standalone builds without the optional repository font.
    std::error_code ec;
    if (!m_config.debugFontPath.empty() && std::filesystem::is_regular_file(
            std::filesystem::path(m_config.debugFontPath), ec))
    {
        static const ImWchar glyphs[] = {0x20, 0xff, 0x11e, 0x11f, 0x130, 0x131, 0x15e, 0x15f, 0};
        // The atlas owns every face, including optional labels and headings.
        const auto family = std::filesystem::path(m_config.debugFontPath).parent_path();
        const auto add = [&](const std::filesystem::path& path, float size, const ImWchar* range)
        {
            return std::filesystem::is_regular_file(path, ec) &&
                io.Fonts->AddFontFromFileTTF(path.string().c_str(), size, nullptr, range);
        };
        static const ImWchar numbers[] = {0x20, 0x7e, 0};
        const auto inter = family.parent_path() / "Inter";
        if (add(m_config.debugFontPath, 16.f, glyphs) &&
            add(m_config.debugFontPath, 31.f, numbers) &&
            add(inter / "Inter-Regular.ttf", 18.f, glyphs) &&
            add(inter / "Inter-SemiBold.ttf", 18.f, glyphs))
            add(inter / "Inter-SemiBold.ttf", 26.f, glyphs);
    }

    // Set display size so ImGui::NewFrame() doesn't assert on zero dimensions.
    auto* window = GetWindow();
    if (window)
    {
        io.DisplaySize = ImVec2(static_cast<float>(m_metrics.width),
                                static_cast<float>(m_metrics.height));
        io.DisplayFramebufferScale = ImVec2(m_metrics.ScaleX(), m_metrics.ScaleY());
    }

    // Initialize the generic overlay renderer and the sandbox ImGui adapter.
    m_imguiGpuReady = false;
    if (IsRenderBackendReady(m_renderBackend.get()))
    {
        m_imguiOverlayAdapter =
            std::make_unique<SandboxImGuiOverlayAdapter>();
        if (!m_imguiOverlayAdapter->Initialize(*m_renderBackend))
        {
            LOG_WARN(kTag, "ImGui GPU renderer init failed — HUD will be invisible.");
            m_imguiOverlayAdapter.reset();
        }
        else
        {
            m_imguiGpuReady = true;
        }
    }

    m_imguiReady = true;
    LOG_INFO(kTag, "ImGui initialised%s.", m_imguiGpuReady ? " with GPU renderer" : " without GPU renderer");
}

void SandboxHost::ShutdownImGui()
{
    if (m_renderBackend && m_imguiOverlayAdapter)
    {
        m_imguiOverlayAdapter->Shutdown(*m_renderBackend);
        m_imguiOverlayAdapter.reset();
    }

    ImGui::DestroyContext();
    m_imguiReady = false;
    m_imguiGpuReady = false;
    LOG_INFO(kTag, "ImGui shut down.");
}

void SandboxHost::RenderImGui(float dt)
{
    if (m_debugHud && m_debugHud->IsVisible())
    {
        m_debugHud->Render(dt, m_tickCounter);
    }

    // ── Render scenario-specific debug UI ─────────────────────────────────────
    if (m_debugHud && m_debugHud->GetMode() == DebugHud::Mode::Expanded)
        m_scenarioManager.RenderDebugUI();

    ImGui::Render();

    // Submit ImGui draw data through the generic overlay API.
    if (IsRenderBackendReady(m_renderBackend.get()) && m_imguiOverlayAdapter)
    {
        m_imguiOverlayAdapter->Render(
            *m_renderBackend, ImGui::GetDrawData());
    }
}

} // namespace SagaSandbox
