// SPDX-License-Identifier: MPL-2.0
/// @file FrameStatsPanel.cpp
/// @brief Frame time sparkline + tick/entity counters.

#include "SagaSandbox/UI/Panels/FrameStatsPanel.h"
#include <SagaEngine/Simulation/WorldState.h>
#include "SagaSandbox/UI/SwissTechnical.h"
#include <imgui.h>
#include <algorithm>
#include <cstdio>

namespace SagaSandbox
{

void FrameStatsPanel::Render(float dt, uint64_t tick)
{
    ImGui::SetNextWindowSize(ImVec2(318, 286), ImGuiCond_FirstUseEver);
    if (!ImGui::Begin(GetTitle().data(), &m_open))
    {
        ImGui::End();
        return;
    }

    // ─── Frame time history ───────────────────────────────────────────────────

    const float ms = dt * 1000.f;
    m_frameTimes[m_historyOffset] = ms;
    m_historyOffset = (m_historyOffset + 1) % kHistorySize;
    m_worstFrameMs  = std::max(m_worstFrameMs, ms);

    if (m_sampleCount < kHistorySize) ++m_sampleCount;
    ImGui::SetWindowFontScale(1.4f);
    ImGui::Text("%.0f FPS", ms > 0 ? 1000.f / ms : 0.f);
    ImGui::SameLine();
    char value[48];
    std::snprintf(value, sizeof(value), "%.2f ms", ms);
    Swiss::Right(value);
    ImGui::SetWindowFontScale(1.f);
    ImGui::SeparatorText("FRAME HISTORY");
    Swiss::History("##ft", "ms", m_frameTimes, m_historyOffset, m_sampleCount);
    Swiss::Metric("Worst frame", "%.3f ms", m_worstFrameMs);
    Swiss::Metric("Tick", "%llu", static_cast<unsigned long long>(tick));

    if (ImGui::Button("Reset worst"))
        m_worstFrameMs = 0.f;

    ImGui::End();
}

} // namespace SagaSandbox
