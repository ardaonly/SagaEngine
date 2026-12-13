// SPDX-License-Identifier: MPL-2.0
#pragma once

#include <SagaEngine/Input/Commands/InputCommandSerializer.h>
#include <SagaEngine/Input/Diagnostics/InputDebugger.h>
#include <imgui.h>
#include <algorithm>
#include <cstdio>

namespace SagaSandbox
{
class InputDebuggerPanel
{
    using Event = SagaEngine::Input::InputTraceEvent;
    using Stage = SagaEngine::Input::TraceStage;
    using Reason = SagaEngine::Input::TraceReason;

public:
    SagaEngine::Input::InputDebugger trace;

    void Reset()
    {
        trace.Clear();
        trace.Resume();
        trace.BreakOn(SagaEngine::Input::TraceBreak::Never);
        selected_ = lastBreak_ = 0;
        filter_.Clear();
        stage_ = trigger_ = target_ = 0;
        issues_ = onlyFrame_ = false;
    }

    void Draw(const char* title)
    {
        using namespace SagaEngine::Input;
        ImGui::SetNextWindowSize(ImVec2(850, 530), ImGuiCond_FirstUseEver);
        if (!ImGui::Begin(title)) { ImGui::End(); return; }

        if (trace.TriggerSerial() != lastBreak_)
        {
            selected_ = lastBreak_ = trace.TriggerSerial();
            onlyFrame_ = false;
        }
        if (trace.Paused())
        {
            if (ImGui::Button("Resume trace")) trace.Resume();
            ImGui::SameLine();
            if (ImGui::Button("Next tick")) trace.Step();
        }
        else if (ImGui::Button("Freeze trace")) trace.Pause();
        ImGui::SameLine();
        if (ImGui::Button("Clear"))
        {
            trace.Clear();
            selected_ = lastBreak_ = 0;
            onlyFrame_ = false;
        }
        ImGui::SameLine();
        ImGui::SetNextItemWidth(145);
        ImGui::Combo("Break on", &trigger_, "Never\0Routing / error\0Action press\0Queue full\0");
        if (trigger_ == 2)
        {
            ImGui::SameLine();
            ImGui::SetNextItemWidth(90);
            ImGui::InputInt("Action ID (0 = any)", &target_);
            target_ = std::max(0, target_);
        }
        trace.BreakOn(static_cast<TraceBreak>(trigger_), static_cast<InputActionId>(target_));
        ImGui::Text("%zu / %zu rows    %llu overwritten    %llu flagged    %llu actions    %llu commands",
            trace.Size(), trace.Capacity(), U64(trace.Overwritten()), U64(trace.Problems()),
            U64(trace.Count(Stage::Action)), U64(trace.Count(Stage::Command)));
        filter_.Draw("Search", 165.f);
        ImGui::SameLine();
        ImGui::SetNextItemWidth(115);
        ImGui::Combo("Stage", &stage_, "All\0Device\0Routing\0Action\0Interaction\0Command\0Transport\0");
        ImGui::SameLine();
        ImGui::Checkbox("Flagged", &issues_);
        const auto* selected = trace.Find(selected_);
        if (selected)
        {
            ImGui::SameLine();
            ImGui::Checkbox("Same tick", &onlyFrame_);
        }
        else onlyFrame_ = false;

        rows_.clear();
        for (size_t n = trace.Size(); n; --n)
        {
            const auto& e = *trace.At(n - 1);
            if (onlyFrame_ && e.frame != selected->frame) continue;
            if (issues_ && !TraceProblem(e.reason)) continue;
            if (stage_ && static_cast<int>(e.stage) != stage_ - 1) continue;
            if (filter_.IsActive())
            {
                char text[320];
                std::snprintf(text, sizeof(text), "%u %s %s %s %s %s %s #%u seq=%u",
                    e.tick, TraceLabel(e.stage), TraceLabel(e.reason), e.control.data(), e.name.data(),
                    e.context.data(), e.owner.data(), e.action, e.command.sequence);
                if (!filter_.PassFilter(text)) continue;
            }
            rows_.push_back(&e);
        }

        const auto flags = ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY |
                           ImGuiTableFlags_Resizable | ImGuiTableFlags_BordersInnerV;
        if (ImGui::BeginTable("Input history", 7, flags, ImVec2(0, -ImGui::GetTextLineHeightWithSpacing() * 6)))
        {
            for (const char* label : {"Tick", "Stage", "Decision", "Control", "Action", "Context", "Value / seq"})
                ImGui::TableSetupColumn(label);
            ImGui::TableSetupScrollFreeze(0, 1);
            ImGui::TableHeadersRow();
            ImGuiListClipper clip;
            clip.Begin(static_cast<int>(rows_.size()));
            while (clip.Step())
                for (int row = clip.DisplayStart; row < clip.DisplayEnd; ++row)
                {
                    const auto& e = *rows_[static_cast<size_t>(row)];
                    ImGui::PushID(static_cast<int>(e.serial));
                    ImGui::TableNextRow();
                    ImGui::TableNextColumn();
                    char label[32];
                    std::snprintf(label, sizeof(label), "%u##event", e.tick);
                    if (ImGui::Selectable(label, selected_ == e.serial, ImGuiSelectableFlags_SpanAllColumns))
                    {
                        selected_ = e.serial;
                        trace.Pause();
                    }
                    ImGui::TableNextColumn();
                    ImGui::TextUnformatted(TraceLabel(e.stage));
                    ImGui::TableNextColumn();
                    if (TraceProblem(e.reason))
                        ImGui::TextColored(ImVec4(1.f, .66f, .26f, 1.f), "%s", TraceLabel(e.reason));
                    else ImGui::TextUnformatted(TraceLabel(e.reason));
                    ImGui::TableNextColumn();
                    ImGui::TextUnformatted(e.control.data());
                    ImGui::TableNextColumn();
                    if (e.name[0]) ImGui::TextUnformatted(e.name.data());
                    else if (e.action) ImGui::Text("#%u", e.action);
                    ImGui::TableNextColumn();
                    ImGui::TextUnformatted(e.context.data());
                    ImGui::TableNextColumn();
                    if (e.stage == Stage::Command || e.stage == Stage::Transport) ImGui::Text("#%u", e.command.sequence);
                    else ImGui::Text("%.2f, %.2f", e.x, e.y);
                    ImGui::PopID();
                }
            ImGui::EndTable();
        }
        if (const auto* event = trace.Find(selected_)) Inspect(*event);
        else if (selected_) ImGui::TextDisabled("Selected event expired. Freeze the trace to keep a selection.");
        else ImGui::TextDisabled("Newest first. Select a row to freeze the trace and inspect its tick.");
        ImGui::End();
    }

private:
    static unsigned long long U64(uint64_t value) { return static_cast<unsigned long long>(value); }

    static void Inspect(const Event& e)
    {
        using namespace SagaEngine::Input;
        ImGui::Text("#%llu  Tick %u  Event %u  Device %u  %llu us  %s / %s",
            U64(e.serial), e.tick, e.ordinal, e.device, U64(e.timestampUs), TraceLabel(e.stage), TraceLabel(e.reason));
        if (e.stage == Stage::Command || e.stage == Stage::Transport)
        {
            const auto& cmd = e.command;
            ImGui::Text("Sequence %u   Target tick %u   Buttons 0x%08X", cmd.sequence, cmd.simulationTick, cmd.buttons);
            if (e.reason == Reason::Acknowledged || e.reason == Reason::RejectedAck) return;
            ImGui::Text("Move %.4f, %.4f   Look %.4f, %.4f", FloatFromFixed(cmd.moveX), FloatFromFixed(cmd.moveY),
                        FloatFromFixed(cmd.lookX), FloatFromFixed(cmd.lookY));
            const auto bytes = InputCommandSerializer::Serialize(cmd);
            char hex[3 * InputCommandSerializer::kWireSize + 1]{};
            for (size_t i = 0; i < bytes.size(); ++i)
                std::snprintf(hex + i * 3, 4, "%02X ", static_cast<unsigned>(bytes[i]));
            ImGui::TextWrapped("%s", hex);
        }
        else
        {
            ImGui::Text("Control %s   Action #%u %s   Context %s", e.control.data(), e.action, e.name.data(), e.context.data());
            if (std::string_view(e.control.data()) == "Touch")
                ImGui::Text("Surface %llu   Finger %llu   Pressure %.3f", U64(e.surface), U64(e.finger), e.pressure);
            if (e.owner[0]) ImGui::Text("Captured by %s", e.owner.data());
            if (e.stage == Stage::Interaction) ImGui::Text("Elapsed %.2f ms   Threshold %.2f ms", e.x, e.y);
            else ImGui::Text("Value %.5f, %.5f", e.x, e.y);
        }
    }

    ImGuiTextFilter filter_;
    std::vector<const Event*> rows_;
    uint64_t selected_ = 0, lastBreak_ = 0;
    int stage_ = 0, trigger_ = 0, target_ = 0;
    bool issues_ = false, onlyFrame_ = false;
};
} // namespace SagaSandbox
