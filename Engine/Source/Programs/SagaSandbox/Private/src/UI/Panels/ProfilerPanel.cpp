// SPDX-License-Identifier: MPL-2.0
/// @file ProfilerPanel.cpp
/// @brief Sandbox HUD profiler panel — sortable sample table.

#include "SagaSandbox/UI/Panels/ProfilerPanel.h"
#include "SagaSandbox/UI/SwissTechnical.h"
#include <imgui.h>
#include <algorithm>
#include <cstdio>

namespace SagaSandbox
{

void ProfilerPanel::Render(float dt, uint64_t /*tick*/)
{
    ImGui::SetNextWindowSize(ImVec2(660, 400), ImGuiCond_FirstUseEver);
    if (!ImGui::Begin(GetTitle().data(), &m_open))
    {
        ImGui::End();
        return;
    }

    // ─── Refresh snapshot at interval ────────────────────────────────────────

    bool dirty = false;
    m_refreshAccum += dt;
    if (m_refreshAccum >= kRefreshInterval)
    {
        dirty = true;
        m_refreshAccum = 0.f;
        m_rows.clear();

        auto raw = SagaEngine::Core::Profiler::Instance().GetAllSamplesSnapshot();
        m_rows.reserve(raw.size());

        for (const auto& [name, stats] : raw)
        {
            const uint64_t calls    = stats.callCount.load(std::memory_order_relaxed);
            const uint64_t totalNs  = stats.totalTimeNs.load(std::memory_order_relaxed);
            const uint64_t minNs    = stats.minTimeNs.load(std::memory_order_relaxed);
            const uint64_t maxNs    = stats.maxTimeNs.load(std::memory_order_relaxed);

            if (calls == 0) continue;

            Row r;
            r.name    = name;
            r.calls   = calls;
            r.totalMs = static_cast<double>(totalNs) / 1'000'000.0;
            r.avgUs   = static_cast<double>(totalNs) / static_cast<double>(calls) / 1000.0;
            r.minUs   = static_cast<double>(minNs) / 1000.0;
            r.maxUs   = static_cast<double>(maxNs) / 1000.0;
            m_rows.push_back(std::move(r));
        }
    }

    // ─── Sort ─────────────────────────────────────────────────────────────────

    ImGui::TextDisabled("%zu samples   /   %.0f ms refresh",
                m_rows.size(), kRefreshInterval * 1000.f);

    if (ImGui::Button("Clear"))
    {
        SagaEngine::Core::Profiler::Instance().Clear();
        m_rows.clear();
    }

    ImGui::SameLine();
    if (ImGui::Button("Dump to File"))
        SagaEngine::Core::Profiler::Instance().DumpReport("profiler_dump.txt");

    ImGui::Separator();

    // ─── Table ────────────────────────────────────────────────────────────────

    constexpr ImGuiTableFlags kFlags =
        ImGuiTableFlags_Resizable    |
        ImGuiTableFlags_Sortable     |
        ImGuiTableFlags_RowBg        |
        ImGuiTableFlags_BordersOuter |
        ImGuiTableFlags_ScrollY;

    if (ImGui::BeginTable("##prof", 6, kFlags, ImVec2(0, 0)))
    {
        ImGui::TableSetupScrollFreeze(0, 1);
        ImGui::TableSetupColumn("Sample",    ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableSetupColumn("Calls",     ImGuiTableColumnFlags_WidthFixed, 70.f);
        ImGui::TableSetupColumn("Total ms",  ImGuiTableColumnFlags_WidthFixed, 80.f);
        ImGui::TableSetupColumn("Avg us",    ImGuiTableColumnFlags_WidthFixed, 70.f);
        ImGui::TableSetupColumn("Min us",    ImGuiTableColumnFlags_WidthFixed, 70.f);
        ImGui::TableSetupColumn("Max us",    ImGuiTableColumnFlags_WidthFixed, 70.f);
        ImGui::TableHeadersRow();

        // Handle click-to-sort on headers
        if (ImGuiTableSortSpecs* sortSpecs = ImGui::TableGetSortSpecs())
        {
            if (sortSpecs->SpecsDirty && sortSpecs->SpecsCount > 0)
            {
                dirty = true;
                m_sortColumn    = sortSpecs->Specs[0].ColumnIndex;
                m_sortAscending = (sortSpecs->Specs[0].SortDirection == ImGuiSortDirection_Ascending);
                sortSpecs->SpecsDirty = false;
            }
        }

        if (dirty)
        {
            std::sort(m_rows.begin(), m_rows.end(), [this](const Row& lhs, const Row& rhs)
            {
                // Reverse the operands so ties stay equal in descending order.
                const Row& a = m_sortAscending ? lhs : rhs;
                const Row& b = m_sortAscending ? rhs : lhs;
                switch (m_sortColumn)
                {
                case 0: return a.name < b.name;
                case 1: return a.calls < b.calls;
                case 2: return a.totalMs < b.totalMs;
                case 3: return a.avgUs < b.avgUs;
                case 4: return a.minUs < b.minUs;
                case 5: return a.maxUs < b.maxUs;
                default: return false;
                }
            });
        }
        char buf[64];
        for (const auto& row : m_rows)
        {
            ImGui::TableNextRow();
            ImGui::TableSetColumnIndex(0); ImGui::TextUnformatted(row.name.c_str());
            ImGui::TableSetColumnIndex(1);
            std::snprintf(buf, sizeof(buf), "%llu", (unsigned long long)row.calls);
            Swiss::Right(buf);
            ImGui::TableSetColumnIndex(2);
            std::snprintf(buf, sizeof(buf), "%.3f", row.totalMs);
            Swiss::Right(buf);
            ImGui::TableSetColumnIndex(3);
            std::snprintf(buf, sizeof(buf), "%.1f", row.avgUs);
            Swiss::Right(buf);
            ImGui::TableSetColumnIndex(4);
            std::snprintf(buf, sizeof(buf), "%.1f", row.minUs);
            Swiss::Right(buf);
            ImGui::TableSetColumnIndex(5);
            std::snprintf(buf, sizeof(buf), "%.1f", row.maxUs);
            Swiss::Right(buf);
        }

        ImGui::EndTable();
    }

    ImGui::End();
}

} // namespace SagaSandbox
