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
    style.GrabMinSize = 8;
    style.IndentSpacing = 16;
    style.WindowTitleAlign = ImVec2(0, 0.5f);
    const auto base = Rgb(0x141519), panel = Rgb(0x1d1f24), field = Rgb(0x26292f);
    const auto line = Rgb(0x3e424b), text = Rgb(0xf3f4f6), blue = Rgb(0x1f5eff);
    const auto hover = Rgb(0x3e424b), pressed = Rgb(0x194fdc);
    auto* c = style.Colors;
    c[ImGuiCol_Text] = text;
    c[ImGuiCol_TextDisabled] = Rgb(0xb0b5bf);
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
    c[ImGuiCol_Header] = field;
    c[ImGuiCol_TabSelected] = pressed;
    c[ImGuiCol_TabDimmed] = base;
    c[ImGuiCol_TabDimmedSelected] = field;
    c[ImGuiCol_ButtonHovered] = c[ImGuiCol_HeaderHovered] = c[ImGuiCol_TabHovered] = hover;
    c[ImGuiCol_FrameBgHovered] = c[ImGuiCol_FrameBgActive] = hover;
    c[ImGuiCol_ButtonActive] = c[ImGuiCol_HeaderActive] = blue;
    c[ImGuiCol_TabSelectedOverline] = c[ImGuiCol_SeparatorActive] = blue;
    c[ImGuiCol_SeparatorHovered] = c[ImGuiCol_SliderGrab] = blue;
    c[ImGuiCol_SliderGrabActive] = c[ImGuiCol_CheckMark] = Rgb(0x82abff);
    c[ImGuiCol_PlotLines] = Rgb(0xc7ccd6);
    c[ImGuiCol_PlotHistogram] = blue;
    c[ImGuiCol_PlotLinesHovered] = c[ImGuiCol_PlotHistogramHovered] = Rgb(0x90afff);
    c[ImGuiCol_TableHeaderBg] = field;
    c[ImGuiCol_TableBorderLight] = c[ImGuiCol_TableBorderStrong] = line;
    c[ImGuiCol_TableRowBg] = panel;
    c[ImGuiCol_TableRowBgAlt] = Rgb(0x26292f);
    c[ImGuiCol_TextSelectedBg] = pressed;
    c[ImGuiCol_DockingPreview] = blue;
    c[ImGuiCol_DockingPreview].w = 0.5f;
}

// Order of the host's per-context atlas. Headless tests need only ImGui's
// default font. Don't keep raw font pointers across context recreation.
enum class Face : int { Data, Number, Label, Strong, Heading };
inline ImFont* Font(Face face)
{
    const auto& fonts = ImGui::GetIO().Fonts->Fonts;
    const int index = static_cast<int>(face);
    return index < fonts.Size ? fonts[index] : ImGui::GetFont();
}

inline ImFont* MetricFont() { return Font(Face::Number); }
inline constexpr float BarPadding = 6.f;
inline float BarHeight() { return Font(Face::Strong)->FontSize + 2 * BarPadding; }

// Geometry from Engine/Content/Editor/Brand/saga-logo-dark.svg (24 x 24).
// The HUD can draw the mark without an SVG loader or an editor dependency.
inline void BrandMark(ImVec2 origin)
{
    const auto at = [origin](float x, float y) { return ImVec2(origin.x + x, origin.y + y); };
    const ImVec2 left[] = {at(3,2), at(9,7), at(11,7), at(11,14), at(13,14), at(13,21), at(3,21)};
    const ImVec2 right[] = {at(21,2), at(21,21), at(14.5f,21), at(14.5f,12.5f),
                            at(12.5f,12.5f), at(12.5f,7), at(15,7)};
    auto* draw = ImGui::GetWindowDrawList();
    draw->AddConcavePolyFilled(left, IM_ARRAYSIZE(left), ImGui::GetColorU32(ImGuiCol_Text));
    draw->AddConcavePolyFilled(right, IM_ARRAYSIZE(right), ImGui::GetColorU32(ImGuiCol_ButtonActive));
    const auto bg = ImGui::GetColorU32(ImGuiCol_MenuBarBg);
    draw->AddRectFilled(at(6,11), at(8.5f,15.5f), bg);
    draw->AddRectFilled(at(16.5f,11), at(19,15.5f), bg);
}

inline void Section(const char* title)
{
    ImGui::Spacing();
    ImGui::Separator();
    ImGui::Spacing();
    ImGui::PushFont(Font(Face::Strong));
    ImGui::TextUnformatted(title);
    ImGui::PopFont();
    ImGui::Spacing();
}

inline void CheckMark(ImVec2 center)
{
    auto* draw = ImGui::GetWindowDrawList();
    const auto ink = ImGui::GetColorU32(ImGuiCol_Text);
    const float x = center.x, y = center.y;
    draw->AddLine({x - 4, y}, {x - 1, y + 3}, ink, 1.7f);
    draw->AddLine({x - 1, y + 3}, {x + 5, y - 3}, ink, 1.7f);
}

// Use native buttons for focus, navigation and input capture.
inline bool Segment(const char* label, float width, bool selected)
{
    ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(
        selected ? ImGuiCol_ButtonActive : ImGuiCol_FrameBg));
    ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, selected ? 0.f : 1.f);
    const bool hit = ImGui::Button(label, {width, 32.f});
    ImGui::PopStyleVar();
    ImGui::PopStyleColor();
    if (selected && width > ImGui::CalcTextSize(label).x + 42)
    {
        const auto pos = ImGui::GetItemRectMin();
        CheckMark({pos.x + 14, pos.y + 16});
    }
    return hit;
}

inline bool Toggle(const char* label, bool& enabled)
{
    const auto p = ImGui::GetCursorScreenPos();
    const float height = ImGui::GetFrameHeight();
    const float width = ImGui::CalcTextSize(label).x + 28;
    ImGui::PushID(label);
    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0,0,0,0));
    const bool hit = ImGui::Button("##toggle", {width, height});
    ImGui::PopStyleColor();
    ImGui::PopID();
    if (hit) enabled = !enabled;
    auto* draw = ImGui::GetWindowDrawList();
    const float y = p.y + height * .5f;
    const ImVec2 a{p.x, y - 9}, b{p.x + 18, y + 9};
    draw->AddRectFilled(a, b, ImGui::GetColorU32(enabled ? ImGuiCol_ButtonActive : ImGuiCol_FrameBg));
    if (enabled) CheckMark({p.x + 9, y});
    else draw->AddRect(a, b, ImGui::GetColorU32(ImGui::IsItemHovered() ?
                          ImGuiCol_CheckMark : ImGuiCol_TextDisabled));
    draw->AddText({p.x + 27, y - ImGui::GetFontSize() * .5f}, ImGui::GetColorU32(ImGuiCol_Text), label);
    return hit;
}

// Keep control edges aligned even when the diagnostic panel is resized.
inline void Field(const char* label)
{
    const float start = ImGui::GetCursorPosX();
    const float available = ImGui::GetContentRegionAvail().x;
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(label);
    if (available >= 248.f) ImGui::SameLine(start + available * .36f);
    ImGui::SetNextItemWidth(-1.f);
}

// Keep the native popup and keyboard navigation, with a quieter disclosure mark.
template<std::size_t N>
void Choice(const char* label, int& current, const char* const (&choices)[N])
{
    ImGui::PushID(label);
    Field(label);
    const auto pos = ImGui::GetCursorScreenPos();
    const float x = pos.x + ImGui::CalcItemWidth() - 14.f;
    const float y = pos.y + ImGui::GetFrameHeight() * .5f;
    ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 1.f);
    const bool open = ImGui::BeginCombo("##choice", choices[current], ImGuiComboFlags_NoArrowButton);
    ImGui::PopStyleVar();
    if (open)
    {
        for (int i = 0; i < static_cast<int>(N); ++i)
        {
            const bool selected = i == current;
            if (ImGui::Selectable(choices[i], selected)) current = i;
            if (selected) ImGui::SetItemDefaultFocus();
        }
        ImGui::EndCombo();
    }
    auto* draw = ImGui::GetWindowDrawList();
    const auto color = ImGui::GetColorU32(open ? ImGuiCol_CheckMark : ImGuiCol_Text);
    const float direction = open ? -2.f : 2.f;
    draw->AddLine({x - 4, y - direction}, {x, y + direction}, color, 1.4f);
    draw->AddLine({x, y + direction}, {x + 4, y - direction}, color, 1.4f);
    ImGui::PopID();
}

inline void Range(const char* label, float& value, float low, float high, const char* format)
{
    ImGui::PushID(label);
    Field(label);
    const float readout = ImGui::CalcTextSize("0.00x").x + 12.f;
    const float room = ImGui::GetContentRegionAvail().x;
    ImGui::SetNextItemWidth((std::max)(24.f, room - readout - ImGui::GetStyle().ItemSpacing.x));
    ImGui::PushStyleColor(ImGuiCol_FrameBg, ImVec4(0, 0, 0, 0));
    ImGui::PushStyleColor(ImGuiCol_SliderGrab, ImVec4(0, 0, 0, 0));
    ImGui::PushStyleColor(ImGuiCol_SliderGrabActive, ImVec4(0, 0, 0, 0));
    ImGui::SliderFloat("##range", &value, low, high, "", ImGuiSliderFlags_AlwaysClamp |
                       ImGuiSliderFlags_NoInput | ImGuiSliderFlags_NoRoundToFormat);
    ImGui::PopStyleColor(3);
    const auto a = ImGui::GetItemRectMin(), b = ImGui::GetItemRectMax();
    const float y = (a.y + b.y) * 0.5f;
    const float half = ImGui::GetStyle().GrabMinSize * 0.5f;
    const float x = a.x + half + 2 + (b.x - a.x - 2 * half - 4) * (value - low) / (high - low);
    auto* draw = ImGui::GetWindowDrawList();
    draw->AddRectFilled({a.x, y - 2}, {b.x, y + 2}, ImGui::GetColorU32(ImGuiCol_Border));
    draw->AddRectFilled({a.x, y - 2}, {x, y + 2}, ImGui::GetColorU32(ImGuiCol_ButtonActive));
    draw->AddRectFilled({x - half, y - 8}, {x + half, y + 8},
        ImGui::GetColorU32(ImGui::IsItemActive() ? ImGuiCol_Text : ImGuiCol_CheckMark));
    ImGui::SameLine();
    ImGui::SetNextItemWidth(readout);
    // Keep precise keyboard entry and Ctrl-click editing on the numeric field.
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(3, ImGui::GetStyle().FramePadding.y));
    ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 1.f);
    ImGui::DragFloat("##value", &value, (high - low) * .005f, low, high, format,
                     ImGuiSliderFlags_AlwaysClamp | ImGuiSliderFlags_NoRoundToFormat);
    ImGui::PopStyleVar(2);
    ImGui::PopID();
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
    const float labelWidth = ImGui::CalcTextSize(label).x;
    ImGui::TextDisabled("%s", label);
    ImGui::PushFont(Font(Face::Data));
    if (ImGui::GetContentRegionAvail().x > ImGui::CalcTextSize(value).x +
        labelWidth + 12) ImGui::SameLine();
    Right(value);
    ImGui::PopFont();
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
