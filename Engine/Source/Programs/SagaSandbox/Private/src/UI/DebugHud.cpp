// SPDX-License-Identifier: MPL-2.0
/// @file DebugHud.cpp
/// @brief Composite ImGui HUD — initialises builtin panels and drives render.

#include "SagaSandbox/UI/DebugHud.h"
#include "SagaSandbox/Core/ScenarioManager.h"
#include "SagaSandbox/UI/Panels/FrameStatsPanel.h"
#include "SagaSandbox/UI/Panels/ProfilerPanel.h"
#include "SagaSandbox/UI/Panels/MemoryStatsPanel.h"
#include "SagaSandbox/UI/Panels/NetworkStatsPanel.h"
#include "SagaSandbox/UI/Panels/EventLogPanel.h"
#include "SagaSandbox/UI/Panels/ScenarioPickerPanel.h"
#include "SagaSandbox/UI/SwissTechnical.h"
#include <imgui.h>

namespace SagaSandbox
{

// ─── Construction ─────────────────────────────────────────────────────────────

DebugHud::DebugHud(const ScenarioManager& scenarioManager)
    : m_scenarioManager(scenarioManager)
{}

DebugHud::~DebugHud() = default;

// ─── Lifecycle ────────────────────────────────────────────────────────────────

void DebugHud::Init()
{
    if (m_initialized) return;

    // Builtin panels — order determines default docking priority
    m_builtinPanels.push_back(std::make_unique<FrameStatsPanel>());
    m_builtinPanels.push_back(std::make_unique<MemoryStatsPanel>());
    m_builtinPanels.push_back(std::make_unique<ProfilerPanel>());
    m_builtinPanels.push_back(std::make_unique<NetworkStatsPanel>());
    m_builtinPanels.push_back(
        std::make_unique<ScenarioPickerPanel>(
            const_cast<ScenarioManager&>(m_scenarioManager)
        )
    );
    m_builtinPanels.push_back(std::make_unique<EventLogPanel>());

    // Open panels on demand. Six overlapping windows obscure the active scene.
    for (auto& panel : m_builtinPanels) panel->Close();
    m_initialized = true;
}

void DebugHud::Shutdown()
{
    m_scenarioPanels.clear();
    m_builtinPanels.clear();
    m_initialized = false;
}

// ─── Per-frame rendering ──────────────────────────────────────────────────────

void DebugHud::Render(float dt, uint64_t tick)
{
    if (!IsVisible() || !m_initialized) return;
    if (m_mode == Mode::Minimal)
    {
        RenderFpsOverlay(dt);
        return;
    }

    RenderMainMenuBar();
    RenderDockspace();

    if (m_showFpsOverlay)
        RenderFpsOverlay(dt);

    RenderAllPanels(dt, tick);
}

// ─── Scenario panel injection ─────────────────────────────────────────────────

void DebugHud::PushScenarioPanel(std::unique_ptr<IDebugPanel> panel)
{
    m_scenarioPanels.push_back(std::move(panel));
}

void DebugHud::ClearScenarioPanels()
{
    m_scenarioPanels.clear();
}

// ─── Internal helpers ─────────────────────────────────────────────────────────

void DebugHud::RenderMainMenuBar()
{
    if (!ImGui::BeginMainMenuBar()) return;

    const auto brand = ImGui::GetCursorScreenPos();
    const float brandWidth = ImGui::CalcTextSize("SAGA").x + 16;
    ImGui::GetWindowDrawList()->AddRectFilled(brand, ImVec2(brand.x + brandWidth,
        brand.y + ImGui::GetFrameHeight()), ImGui::GetColorU32(ImGuiCol_ButtonActive));
    ImGui::SetCursorPosX(ImGui::GetCursorPosX() + 8);
    ImGui::TextUnformatted("SAGA");
    ImGui::SetCursorPosX(ImGui::GetCursorPosX() + 8);
    ImGui::Separator();
    if (ImGui::BeginMenu("Scenarios"))
    {
        const auto active = m_scenarioManager.GetActiveScenarioId();
        for (auto* scenario : m_scenarioManager.GetAllDescriptors())
        {
            ImGui::PushID(scenario->id.data(), scenario->id.data() + scenario->id.size());
            if (ImGui::MenuItem(scenario->displayName.data(), nullptr, active == scenario->id))
                const_cast<ScenarioManager&>(m_scenarioManager).RequestSwitch(scenario->id);
            ImGui::PopID();
        }
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu("Sandbox"))
    {
        if (ImGui::MenuItem("Minimal HUD", "F1")) SetMode(Mode::Minimal);
        if (ImGui::MenuItem("Hide HUD")) SetMode(Mode::Hidden);

        ImGui::MenuItem("FPS Overlay", nullptr, &m_showFpsOverlay);

        ImGui::Separator();

        if (ImGui::MenuItem("Stop Scenario"))
            const_cast<ScenarioManager&>(m_scenarioManager).RequestStop();

        ImGui::EndMenu();
    }

    if (ImGui::BeginMenu("Panels"))
    {
        for (auto& panel : m_builtinPanels)
        {
            bool open = panel->IsOpen();
            if (ImGui::MenuItem(panel->GetTitle().data(), nullptr, open))
            {
                if (open) panel->Close();
                else panel->Open();
            }
        }
        ImGui::EndMenu();
    }

    const auto activeId = m_scenarioManager.GetActiveScenarioId();
    const char* name = activeId.empty() ? "Idle" : activeId.c_str();
    const float width = ImGui::CalcTextSize(name).x + ImGui::CalcTextSize("F1  HUD    /").x + 24;
    if (ImGui::GetContentRegionAvail().x > width)
    {
        ImGui::SetCursorPosX(ImGui::GetContentRegionMax().x - width);
        ImGui::TextDisabled("F1  HUD    /");
        ImGui::TextUnformatted(name);
    }
    ImGui::EndMainMenuBar();
}

void DebugHud::RenderDockspace()
{
    // Full-screen dockspace beneath the menu bar
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(vp->WorkPos);
    ImGui::SetNextWindowSize(vp->WorkSize);
    ImGui::SetNextWindowViewport(vp->ID);

    ImGuiWindowFlags flags =
        ImGuiWindowFlags_NoDocking          |
        ImGuiWindowFlags_NoTitleBar         |
        ImGuiWindowFlags_NoCollapse         |
        ImGuiWindowFlags_NoResize           |
        ImGuiWindowFlags_NoMove             |
        ImGuiWindowFlags_NoBringToFrontOnFocus |
        ImGuiWindowFlags_NoNavFocus         |
        ImGuiWindowFlags_NoBackground;

    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.f);

    ImGui::Begin("##dockspace_root", nullptr, flags);
    ImGui::PopStyleVar(3);

    const ImGuiID dockId = ImGui::GetID("SandboxDock");
    ImGui::DockSpace(dockId, ImVec2(0, 0), ImGuiDockNodeFlags_PassthruCentralNode);

    ImGui::End();
}

void DebugHud::RenderFpsOverlay(float dt)
{
    const auto* vp = ImGui::GetMainViewport();
    const float top = m_mode == Mode::Expanded ? ImGui::GetFrameHeight() : 0.f;
    ImGui::SetNextWindowPos(ImVec2(vp->Pos.x + vp->Size.x - 16, vp->Pos.y + top + 16),
                            ImGuiCond_Always, ImVec2(1, 0));
    constexpr auto flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoInputs |
        ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings |
        ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoDocking;
    if (ImGui::Begin("##fps_overlay", nullptr, flags))
    {
        ImGui::Text("%5.0f", dt > 0 ? 1.f / dt : 0.f);
        ImGui::SameLine();
        ImGui::TextDisabled("FPS");
        ImGui::SameLine();
        ImGui::Text("%7.2f", dt * 1000);
        ImGui::SameLine();
        ImGui::TextDisabled("ms");
    }
    ImGui::End();
}

void DebugHud::RenderAllPanels(float dt, uint64_t tick)
{
    for (auto& panel : m_builtinPanels)
    {
        if (panel->IsOpen())
            panel->Render(dt, tick);
    }

    for (auto& panel : m_scenarioPanels)
    {
        if (panel->IsOpen())
            panel->Render(dt, tick);
    }
}

} // namespace SagaSandbox
