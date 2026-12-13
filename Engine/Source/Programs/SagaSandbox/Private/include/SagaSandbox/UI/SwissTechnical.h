// SPDX-License-Identifier: MPL-2.0
#pragma once

#include <imgui.h>
#include <algorithm>
#include <array>
#include <cstdio>

namespace SagaSandbox::Swiss
{
// Debug presentation belongs to the sandbox. No editor, game UI or renderer dependency.
inline ImVec4 Rgb(unsigned value)
{
    return {float((value >> 16) & 255) / 255, float((value >> 8) & 255) / 255,
            float(value & 255) / 255, 1};
}

inline void Apply()
{
    ImGuiStyle& style = ImGui::GetStyle();
    style.WindowRounding = style.ChildRounding = style.PopupRounding = 0;
    style.FrameRounding = style.GrabRounding = style.ScrollbarRounding = style.TabRounding = 0;
    style.WindowBorderSize = style.ChildBorderSize = style.PopupBorderSize = 1;
    style.FrameBorderSize = 0;
    style.WindowPadding = ImVec2(16, 12);
    style.FramePadding = ImVec2(8, 5);
    style.ItemSpacing = ImVec2(8, 8);
    style.ItemInnerSpacing = ImVec2(6, 4);
    style.CellPadding = ImVec2(6, 4);
    style.ScrollbarSize = 10;
    style.GrabMinSize = 10;
    style.IndentSpacing = 16;
    style.WindowTitleAlign = ImVec2(0, 0.5f);
    const auto base = Rgb(0x17181b), panel = Rgb(0x222328), field = Rgb(0x292b30);
    const auto line = Rgb(0x383a40), text = Rgb(0xe6e6e3), blue = Rgb(0x1f5eff);
    const auto hover = Rgb(0x383a40), pressed = Rgb(0x194fdc);
    auto* c = style.Colors;
    c[ImGuiCol_Text] = text;
    c[ImGuiCol_TextDisabled] = Rgb(0xaeb1b9);
    c[ImGuiCol_WindowBg] = c[ImGuiCol_PopupBg] = panel;
    c[ImGuiCol_ChildBg] = c[ImGuiCol_MenuBarBg] = base;
    c[ImGuiCol_Border] = c[ImGuiCol_Separator] = line;
    c[ImGuiCol_BorderShadow] = ImVec4(0, 0, 0, 0);
    c[ImGuiCol_TitleBg] = c[ImGuiCol_TitleBgCollapsed] = base;
    c[ImGuiCol_TitleBgActive] = base;
    c[ImGuiCol_ResizeGrip] = line;
    c[ImGuiCol_ResizeGripHovered] = hover;
    c[ImGuiCol_ResizeGripActive] = blue;
    c[ImGuiCol_ScrollbarBg] = base;
    c[ImGuiCol_ScrollbarGrab] = line;
    c[ImGuiCol_ScrollbarGrabHovered] = Rgb(0x62656d);
    c[ImGuiCol_ScrollbarGrabActive] = blue;
    c[ImGuiCol_FrameBg] = c[ImGuiCol_Button] = c[ImGuiCol_Tab] = field;
    c[ImGuiCol_Header] = c[ImGuiCol_TabSelected] = pressed;
    c[ImGuiCol_TabDimmed] = base;
    c[ImGuiCol_TabDimmedSelected] = field;
    c[ImGuiCol_ButtonHovered] = c[ImGuiCol_HeaderHovered] = c[ImGuiCol_TabHovered] = hover;
    c[ImGuiCol_FrameBgHovered] = c[ImGuiCol_FrameBgActive] = hover;
    c[ImGuiCol_ButtonActive] = c[ImGuiCol_HeaderActive] = blue;
    c[ImGuiCol_TabSelectedOverline] = c[ImGuiCol_SeparatorActive] = blue;
    c[ImGuiCol_SeparatorHovered] = c[ImGuiCol_SliderGrab] = blue;
    c[ImGuiCol_SliderGrabActive] = c[ImGuiCol_CheckMark] = Rgb(0x6a9bff);
    c[ImGuiCol_PlotLines] = c[ImGuiCol_PlotHistogram] = blue;
    c[ImGuiCol_PlotLinesHovered] = c[ImGuiCol_PlotHistogramHovered] = Rgb(0x90afff);
    c[ImGuiCol_TableHeaderBg] = field;
    c[ImGuiCol_TableBorderLight] = c[ImGuiCol_TableBorderStrong] = line;
    c[ImGuiCol_TableRowBg] = panel;
    c[ImGuiCol_TableRowBgAlt] = Rgb(0x292b30);
    c[ImGuiCol_TextSelectedBg] = pressed;
    c[ImGuiCol_DockingPreview] = blue;
    c[ImGuiCol_DockingPreview].w = 0.5f;
}

inline void Section(const char* title)
{
    ImGui::Spacing();
    ImGui::Separator();
    ImGui::TextColored(ImGui::GetStyleColorVec4(ImGuiCol_CheckMark), "%s", title);
}

// Keep control edges aligned even when the diagnostic panel is resized.
inline void Field(const char* label)
{
    const float start = ImGui::GetCursorPosX();
    const float available = ImGui::GetContentRegionAvail().x;
    ImGui::AlignTextToFramePadding();
    ImGui::TextDisabled("%s", label);
    if (available >= 248.f) ImGui::SameLine(start + available * .40f);
    ImGui::SetNextItemWidth(-1.f);
}

inline void Right(const char* value)
{
    const float spare = ImGui::GetContentRegionAvail().x - ImGui::CalcTextSize(value, nullptr, false).x;
    if (spare > 0) ImGui::SetCursorPosX(ImGui::GetCursorPosX() + spare);
    ImGui::TextUnformatted(value);
}

template<class... Args>
void Metric(const char* label, const char* format, Args... args)
{
    char value[80];
    std::snprintf(value, sizeof(value), format, args...);
    ImGui::TextDisabled("%s", label);
    if (ImGui::GetContentRegionAvail().x > ImGui::CalcTextSize(value).x +
        ImGui::CalcTextSize(label).x + 12) ImGui::SameLine();
    Right(value);
}

template<std::size_t N>
void History(const char* id, const char* unit, const std::array<float, N>& values,
             int offset, int count)
{
    if (count <= 0) return;
    const float high = (std::max)(1.f, *std::max_element(values.begin(), values.end()));
    char scale[80];
    std::snprintf(scale, sizeof(scale), "0 - %.1f %s", high, unit);
    ImGui::TextDisabled("%d samples", count);
    ImGui::SameLine();
    Right(scale);
    ImGui::PlotLines(id, values.data(), count, count == int(N) ? offset : 0,
                     nullptr, 0.f, high, ImVec2(-1, 56));
}
} // namespace SagaSandbox::Swiss
