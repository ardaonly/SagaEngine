// SPDX-License-Identifier: MPL-2.0
/// @file MemoryStatsPanel.cpp
/// @brief Sandbox HUD memory panel — reads MemoryTracker each frame.

#include "SagaSandbox/UI/Panels/MemoryStatsPanel.h"
#include <SagaEngine/Core/Memory/MemoryTracker.h>
#include "SagaSandbox/UI/SwissTechnical.h"
#include <imgui.h>
#include <cstdio>

namespace SagaSandbox
{

void MemoryStatsPanel::Render(float /*dt*/, uint64_t /*tick*/)
{
    ImGui::SetNextWindowSize(ImVec2(318, 278), ImGuiCond_FirstUseEver);
    if (!ImGui::Begin(GetTitle().data(), &m_open))
    {
        ImGui::End();
        return;
    }

    // ─── Pull live data ───────────────────────────────────────────────────────

    const auto& tracker = SagaEngine::Core::MemoryTracker::Instance();
    const size_t totalBytes  = tracker.GetTotalAllocated();
    const size_t totalAllocs = tracker.GetAllocationCount();
    const float  totalMB     = static_cast<float>(totalBytes) / (1024.f * 1024.f);

    if (totalBytes > m_peakAllocated)
        m_peakAllocated = totalBytes;

    // ─── History ring buffer ─────────────────────────────────────────────────

    m_allocHistory[m_historyOffset] = totalMB;
    m_historyOffset = (m_historyOffset + 1) % kHistorySize;

    // ─── Render ───────────────────────────────────────────────────────────────

    if (m_sampleCount < kHistorySize) ++m_sampleCount;
    ImGui::SeparatorText("TRACKED MEMORY");
    Swiss::History("##mem", "MiB", m_allocHistory, m_historyOffset, m_sampleCount);
    Swiss::Metric("Allocations", "%zu", totalAllocs);
    Swiss::Metric("Live", "%.3f MiB", totalMB);
    Swiss::Metric("Peak observed", "%.3f MiB",
                  static_cast<float>(m_peakAllocated) / (1024.f * 1024.f));

    if (ImGui::Button("Dump Leaks to Log"))
    {
        SagaEngine::Core::MemoryTracker::Instance().DumpLeaks();
    }

    ImGui::End();
}

} // namespace SagaSandbox
