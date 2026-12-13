// SPDX-License-Identifier: MPL-2.0
#pragma once

#include <SagaEngine/Platform/IWindow.h>
#include <SagaEngine/UI/RuntimeUiBootstrapper.h>
#include "SagaSandbox/UI/SwissTechnical.h"
#include <imgui.h>
#include <string_view>

namespace SagaSandbox
{
/// Debug-only preview. The game still owns its documents, events and layout.
class RuntimeUiPreview
{
public:
    SagaEngine::UI::UiViewport viewport;
    SagaEngine::UI::UiViewportMapping mapping;

    bool Refresh(const Saga::WindowMetrics& host)
    {
        if (!host.Drawable()) return false;
        const auto old = viewport;
        viewport = resolution_ ? presets_[resolution_] :
            SagaEngine::UI::UiViewport{host.pixelWidth, host.pixelHeight};
        viewport.pixelRatio = dpi_ ? densities_[dpi_] : host.ScaleX();
        viewport.scaling.mode = static_cast<SagaEngine::UI::UiScaleMode>(mode_);
        viewport.scaling.userScale = zoom_;
        mapping = SagaEngine::UI::UiViewportMapping::Fit(viewport,
            host.width, host.height, host.pixelWidth, host.pixelHeight);
        return viewport.width != old.width || viewport.height != old.height ||
            viewport.pixelRatio != old.pixelRatio || viewport.Density() != old.Density();
    }

    void ObservePointer(const SagaEngine::UI::UiInputFrameResult::Pointer& sample)
    {
        pointer_ = ImVec2(static_cast<float>(sample.windowX), static_cast<float>(sample.windowY));
        mapped_ = ImVec2(static_cast<float>(sample.pixelX), static_cast<float>(sample.pixelY));
    }

    bool Begin(const SagaEngine::UI::UiRuntimeContext& ui, bool rendered)
    {
        const auto& vp = *ImGui::GetMainViewport();
        const float top = Swiss::BarHeight();
        const float height = (std::max)(vp.Size.y - top, 120.f);
        const bool narrow = vp.Size.x < 820;
        if (compact_ != narrow)
        {
            compact_ = narrow;
            collapsed_ = narrow;
        }
        ImGui::SetNextWindowPos({vp.Pos.x, vp.Pos.y + top}, ImGuiCond_FirstUseEver);
        ImGui::SetNextWindowSize({352, height}, ImGuiCond_FirstUseEver);
        const float minWidth = (std::min)(300.f, vp.Size.x);
        const float panelHeight = collapsed_ ? 54.f : height;
        ImGui::SetNextWindowSizeConstraints({minWidth, panelHeight}, {vp.Size.x, panelHeight});
        ImGui::PushFont(Swiss::Font(Swiss::Face::Label));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {20, 12});
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, {10, 7});
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {8, 8});
        const auto flags = ImGuiWindowFlags_NoTitleBar |
            (collapsed_ ? ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse : 0);
        if (!ImGui::Begin("Runtime UI###SagaRuntimeInspector", nullptr, flags)) return false;
        ImGui::PushFont(Swiss::Font(Swiss::Face::Heading));
        ImGui::TextUnformatted("Runtime UI");
        ImGui::PopFont();
        ImGui::SameLine();
        const float buttonX = ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x - 32.f;
        if (rendered && ImGui::GetContentRegionAvail().x >= 116.f)
        {
            ImGui::SetCursorPosX(buttonX - 62);
            ImGui::AlignTextToFramePadding();
            ImGui::TextDisabled("Live");
            const auto pos = ImGui::GetItemRectMin();
            const float centerY = pos.y + ImGui::GetItemRectSize().y * 0.5f;
            ImGui::GetWindowDrawList()->AddRectFilled({pos.x - 14, centerY - 3.5f},
                {pos.x - 7, centerY + 3.5f}, ImGui::GetColorU32(ImGuiCol_CheckMark));
            ImGui::SameLine();
        }
        ImGui::SetCursorPosX(buttonX);
        if (ImGui::Button(collapsed_ ? "+##expand" : "-##collapse", {32, 28})) collapsed_ = !collapsed_;
        if (ImGui::IsItemHovered()) ImGui::SetTooltip(collapsed_ ? "Expand inspector" : "Collapse inspector");
        if (collapsed_) return false;
        ImGui::Spacing();
        ShowCounters(ui.LastRenderStats());
        ImGui::Spacing();
        ShowTabs();
        if (!rendered) ImGui::TextUnformatted("Overlay unavailable");
        return true;
    }

    void End() const
    {
        ImGui::End();
        ImGui::PopStyleVar(3);
        ImGui::PopFont();
    }

    bool InspectingInput() const { return inspect_; }

    bool ChooseDarkTheme(bool dark) const
    {
        Swiss::Field("Theme");
        const float width = (ImGui::GetContentRegionAvail().x - 4) * .5f;
        const bool lightHit = Swiss::Segment("Light", width, !dark);
        ImGui::SameLine(0, 4);
        const bool darkHit = Swiss::Segment("Dark", width, dark);
        return dark ? lightHit : darkHit;
    }

    void ShowViewport(const Saga::WindowMetrics& host)
    {
        Swiss::Section("Viewport");
        if (host.width != host.pixelWidth || host.height != host.pixelHeight)
            Swiss::Metric("Window / pixels", "%ux%u / %ux%u", host.width, host.height,
                          host.pixelWidth, host.pixelHeight);
        Swiss::Metric("Canvas", "%u x %u   %.2f px/dp", viewport.width,
                      viewport.height, viewport.Density());
        ImGui::Spacing();
        Swiss::Choice("Resolution", resolution_, {"Live window", "1024 x 768", "1280 x 720",
                      "1920 x 1080", "1920 x 1200", "2560 x 1440", "3440 x 1440", "3840 x 2160"});
        Swiss::Choice("DPI", dpi_, {"System", "100%", "125%", "150%", "200%"});
        Swiss::Choice("Scale mode", mode_, {"Native", "Fixed pixels", "Match width",
                      "Match height", "Shortest side", "Fit"});
        Swiss::Range("UI scale", zoom_, 0.75f, 2.f, "%.2fx");
        Swiss::Range("Safe inset", inset_, 0.f, 15.f, "%.0f%%");
        ImGui::Spacing();
        ImGui::Separator();
        ImGui::Spacing();
        Swiss::Toggle("Element bounds", bounds_);
        if (ImGui::GetContentRegionAvail().x > 270) ImGui::SameLine();
        ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 1.f);
        const bool reset = ImGui::Button("Reset preview", ImVec2(-1, 0));
        ImGui::PopStyleVar();
        if (reset)
        {
            resolution_ = dpi_ = mode_ = 0;
            zoom_ = 1;
            inset_ = 0;
            bounds_ = false;
        }
    }

    void ShowInput(const SagaEngine::UI::UiRuntimeContext& ui) const
    {
        Swiss::Section("Focus and capture");
        const auto state = ui.Interaction();
        Swiss::Metric("Hover / focus", "%s / %s",
                      state.hoveredId.empty() ? "-" : state.hoveredId.c_str(),
                      state.focusedId.empty() ? "-" : state.focusedId.c_str());
        Swiss::Metric("Window pointer", "%.0f, %.0f", pointer_.x, pointer_.y);
        Swiss::Metric("Mapped pointer", "%.0f, %.0f", mapped_.x, mapped_.y);
    }

    void ShowGuides(const SagaEngine::UI::UiRuntimeContext& ui, std::string_view menu) const
    {
        if (resolution_) Outline(viewport.SafeBounds(0), IM_COL32(140, 166, 190, 210));
        if (inset_ > 0) Outline(viewport.SafeBounds(inset_ * 0.01f), IM_COL32(245, 190, 60, 230));
        if (bounds_ && !menu.empty())
        {
            const auto screen = SagaEngine::UI::UiScreenId::FromString(std::string(menu));
            for (const char* id : {"open", "close", "text", "theme", "contrast", "back", "pause"})
                if (const auto rect = ui.ElementBounds(screen, id))
                    Outline(*rect, IM_COL32(106, 155, 255, 240));
        }
    }

private:
    static void ShowCounters(const SagaEngine::UI::UiRenderStats& stats)
    {
        if (!ImGui::BeginTable("##render", 3, ImGuiTableFlags_SizingStretchSame |
                                               ImGuiTableFlags_BordersInnerV)) return;
        ImGui::PushFont(Swiss::Font(Swiss::Face::Data));
        for (const char* label : {"DRAWS", "TEXTURES", "GEOMETRY"})
        {
            ImGui::TableNextColumn();
            ImGui::TextDisabled("%s", label);
        }
        ImGui::PopFont();
        ImGui::PushFont(Swiss::MetricFont());
        for (const auto count : {stats.drawCallCount, stats.textureCount, stats.compiledGeometryCount})
        {
            ImGui::TableNextColumn();
            ImGui::Text("%zu", static_cast<std::size_t>(count));
        }
        ImGui::PopFont();
        ImGui::EndTable();
    }

    void ShowTabs()
    {
        ImGui::PushFont(Swiss::Font(Swiss::Face::Strong));
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0, 0, 0, 0));
        const float width = ImGui::GetContentRegionAvail().x * .5f;
        const auto line = ImGui::GetCursorScreenPos();
        for (int i = 0; i < 2; ++i)
        {
            if (i) ImGui::SameLine(0, 0);
            if (ImGui::Button(i ? "Input" : "Preview", {width, 36})) inspect_ = i == 1;
        }
        auto* draw = ImGui::GetWindowDrawList();
        const float y = ImGui::GetItemRectMax().y;
        const float x = line.x + (inspect_ ? width : 0.f);
        draw->AddRectFilled({line.x, y - 1}, {line.x + width * 2, y}, ImGui::GetColorU32(ImGuiCol_Separator));
        draw->AddRectFilled({x, y - 3}, {x + width, y}, ImGui::GetColorU32(ImGuiCol_ButtonActive));
        ImGui::PopStyleColor();
        ImGui::PopFont();
        ImGui::Spacing();
    }

    bool inspect_ = false, compact_ = false, collapsed_ = false;

    void Outline(SagaEngine::UI::UiElementBounds r, ImU32 color) const
    {
        const auto point = [this](float x, float y)
        {
            return ImVec2((mapping.left + x * mapping.fit) / mapping.windowScaleX,
                          (mapping.top + y * mapping.fit) / mapping.windowScaleY);
        };
        ImGui::GetBackgroundDrawList()->AddRect(point(r.x, r.y),
            point(r.x + r.width, r.y + r.height), color);
    }

    static constexpr SagaEngine::UI::UiViewport presets_[] = {
        {}, {1024, 768}, {1280, 720}, {1920, 1080}, {1920, 1200},
        {2560, 1440}, {3440, 1440}, {3840, 2160}};
    static constexpr float densities_[] = {1, 1, 1.25f, 1.5f, 2};
    ImVec2 pointer_{}, mapped_{};
    int resolution_ = 0, dpi_ = 0, mode_ = 0;
    float zoom_ = 1, inset_ = 0;
    bool bounds_ = false;
};
} // namespace SagaSandbox
