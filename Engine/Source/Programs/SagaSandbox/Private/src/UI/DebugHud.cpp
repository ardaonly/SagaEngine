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
    m_sampleCount = m_nextSample = 0;
    m_frameMs.fill(0.f);
    m_initialized = false;
}

// ─── Per-frame rendering ──────────────────────────────────────────────────────

void DebugHud::Render(float dt, uint64_t tick)
{
    if (!IsVisible() || !m_initialized) return;
    if (m_mode == Mode::Minimal)
    {
        if (m_showFpsOverlay) RenderFpsOverlay(dt);
        return;
    }

    ImGui::PushFont(Swiss::Font(Swiss::Face::Strong));
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(8, Swiss::BarPadding));
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(16, 6));
    RenderMainMenuBar(dt);
    ImGui::PopStyleVar(2);
    ImGui::PopFont();
    RenderDockspace();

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

void DebugHud::RenderMainMenuBar(float dt)
{
    if (!ImGui::BeginMainMenuBar()) return;

    const auto origin = ImGui::GetWindowPos();
    const float height = ImGui::GetWindowHeight();
    auto* draw = ImGui::GetWindowDrawList();
    const auto ink = ImGui::GetColorU32(ImGuiCol_Text);
    const float y = origin.y + height * .5f;
    Swiss::BrandMark({origin.x + 16, y - 12});
    ImGui::SetCursorPosX(48);
    ImGui::TextUnformatted("SAGA");
    ImGui::Separator();
    ImGui::PushFont(Swiss::Font(Swiss::Face::Label));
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

    ImGui::PopFont();
    const float right = origin.x + ImGui::GetWindowWidth() - 20;
    const float left = ImGui::GetCursorScreenPos().x + 12;
    float edge = right;
    const float baseline = y - ImGui::GetFontSize() * .5f;
    const auto muted = ImGui::GetColorU32(ImGuiCol_TextDisabled);
    auto* mono = Swiss::Font(Swiss::Face::Data);
    const float timingWidth = mono->CalcTextSizeA(mono->FontSize, 10000.f, 0, "00000 FPS    000.00 ms").x;
    if (m_showFpsOverlay && right - left >= timingWidth)
    {
        const float ms = dt * 1000.f;
        m_frameMs[m_nextSample] = ms;
        m_nextSample = (m_nextSample + 1) % static_cast<int>(m_frameMs.size());
        m_sampleCount = (std::min)(m_sampleCount + 1, static_cast<int>(m_frameMs.size()));
        float total = 0;
        for (int i = 0; i < m_sampleCount; ++i) total += m_frameMs[i];
        const float average = total / static_cast<float>(m_sampleCount);
        char text[64];
        std::snprintf(text, sizeof(text), "%5.0f FPS   %7.2f ms", average > 0 ? 1000.f / average : 0.f, average);
        edge -= timingWidth;
        draw->AddText(mono, mono->FontSize, {edge, y - mono->FontSize * .5f}, ink, text);
        if (edge - left >= 112)
        {
            edge -= 98;
            const float peak = (std::max)(1.f, *std::max_element(m_frameMs.begin(), m_frameMs.end()));
            draw->AddLine({edge, y + 9}, {edge + 80, y + 9}, ImGui::GetColorU32(ImGuiCol_Border));
            if (ImGui::IsMouseHoveringRect({edge, y - 10}, {edge + 80, y + 10}))
                ImGui::SetTooltip("Frame time   0 - %.2f ms   /   %d frames", peak, m_sampleCount);
            std::array<ImVec2, 80> points;
            for (int i = 0; i < m_sampleCount; ++i)
            {
                const auto index = (m_nextSample + m_frameMs.size() - 1 - i) % m_frameMs.size();
                points[i] = {edge + 79 - i, y + 9 - 18 * m_frameMs[index] / peak};
            }
            draw->AddPolyline(points.data(), m_sampleCount, ImGui::GetColorU32(ImGuiCol_PlotLines),
                              ImDrawFlags_None, 1.5f);
        }
        edge -= 20;
        draw->AddLine({edge, y - 8}, {edge, y + 8}, ImGui::GetColorU32(ImGuiCol_Separator));
        edge -= 20;
    }
    auto name = m_scenarioManager.ActiveDisplayName();
    if (name.empty()) name = "Idle";
    const auto* end = name.data() + name.size();
    const float nameWidth = ImGui::CalcTextSize(name.data(), end).x;
    if (edge - left > nameWidth + 94)
    {
        draw->AddText({edge - nameWidth, baseline}, ink, name.data(), end);
        const float x = edge - nameWidth - 92;
        draw->AddRect({x, y - 11}, {x + 28, y + 11}, ImGui::GetColorU32(ImGuiCol_Border));
        draw->AddText(mono, mono->FontSize, {x + 6, y - mono->FontSize * .5f}, ink, "F1");
        draw->AddText({x + 36, baseline}, muted, "HUD  /");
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
    ImGui::SetNextWindowPos(ImVec2(vp->Pos.x + vp->Size.x - 16, vp->Pos.y + 16),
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
