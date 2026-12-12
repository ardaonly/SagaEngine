// SPDX-License-Identifier: MPL-2.0
/// @file EventLogPanel.cpp
/// @brief Engine log mirror panel implementation.
///
#include "SagaSandbox/UI/Panels/EventLogPanel.h"
#include "SagaSandbox/UI/SwissTechnical.h"
#include <imgui.h>
#include <chrono>
#include <cstdio>

namespace SagaSandbox
{

EventLogPanel* EventLogPanel::s_instance = nullptr;

// ─── Construction ─────────────────────────────────────────────────────────────

EventLogPanel::EventLogPanel()
{
    s_instance = this;
    SagaEngine::Core::Log::SetSink(&EventLogPanel::LogHook);
}

EventLogPanel::~EventLogPanel()
{
    SagaEngine::Core::Log::SetSink(nullptr);
    s_instance = nullptr;
}

// ─── Sink ─────────────────────────────────────────────────────────────────────

void EventLogPanel::PushLine(SagaEngine::Core::Log::Level level, std::string line)
{
    std::lock_guard lock(m_mutex);
    if (static_cast<int>(m_lines.size()) >= kMaxLines)
        m_lines.pop_front();
    using Clock = std::chrono::steady_clock;
    static const auto start = Clock::now();
    const double elapsed = std::chrono::duration<double>(Clock::now() - start).count();
    m_lines.push_back({level, std::move(line), elapsed});
    m_scrollToEnd = true;
}

void EventLogPanel::LogHook(SagaEngine::Core::Log::Level level,
                             const char* tag, const char* message)
{
    if (!s_instance) return;
    char buf[512];
    std::snprintf(buf, sizeof(buf), "[%s] %s", tag ? tag : "", message ? message : "");
    s_instance->PushLine(level, std::string(buf));
}

// ─── Render ───────────────────────────────────────────────────────────────────

void EventLogPanel::Render(float /*dt*/, uint64_t /*tick*/)
{
    ImGui::SetNextWindowSize(ImVec2(600, 290), ImGuiCond_FirstUseEver);
    if (!ImGui::Begin(GetTitle().data(), &m_open))
    {
        ImGui::End();
        return;
    }

    // ─── Controls ─────────────────────────────────────────────────────────────

    if (ImGui::Button("Clear"))
    {
        std::lock_guard lock(m_mutex);
        m_lines.clear();
    }

    ImGui::SameLine();
    ImGui::Checkbox("Auto-scroll", &m_autoScroll);

    ImGui::SameLine();
    ImGui::SetNextItemWidth(100.f);

    // Level filter combo
    static const char* kLevelNames[] =
        { "Trace", "Debug", "Info", "Warn", "Error", "Critical", "Fatal" };

    int filterIdx = static_cast<int>(m_filterLevel);
    if (ImGui::Combo("Min Level", &filterIdx, kLevelNames, IM_ARRAYSIZE(kLevelNames)))
        m_filterLevel = static_cast<SagaEngine::Core::Log::Level>(filterIdx);

    ImGui::Separator();

    // ─── Log lines ────────────────────────────────────────────────────────────

    ImGui::BeginChild("##log_scroll", ImVec2(0, 0), false,
                      ImGuiWindowFlags_HorizontalScrollbar);

    {
        std::lock_guard lock(m_mutex);
        for (const auto& line : m_lines)
        {
            if (line.level < m_filterLevel) continue;

            using L = SagaEngine::Core::Log::Level;
            const auto color = line.level >= L::Error ? Swiss::Rgb(0xf07575) :
                               line.level == L::Warn ? Swiss::Rgb(0xe8c27a) :
                               line.level == L::Info ? Swiss::Rgb(0x6a9bff) :
                               ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled);
            ImGui::TextDisabled("%8.2fs", line.seconds);
            ImGui::SameLine();
            const auto index = static_cast<unsigned>(line.level);
            ImGui::TextColored(color, "%-8s", index < IM_ARRAYSIZE(kLevelNames)
                               ? kLevelNames[index] : "Unknown");
            ImGui::SameLine();
            ImGui::TextUnformatted(line.text.c_str());
        }
        if (m_scrollToEnd && m_autoScroll && !m_lines.empty())
            ImGui::SetScrollHereY(1.f);
        m_scrollToEnd = false;
    }

    ImGui::EndChild();
    ImGui::End();
}

} // namespace SagaSandbox
