// SPDX-License-Identifier: MPL-2.0
#pragma once

#include <SagaEngine/Platform/IWindow.h>
#include <SagaEngine/UI/RuntimeUiBootstrapper.h>
#include "SagaSandbox/UI/SwissTechnical.h"
#include <imgui.h>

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

    bool Map(SagaEngine::UI::UiInputEvent& event)
    {
        pointer_ = ImVec2(static_cast<float>(event.x), static_cast<float>(event.y));
        if (!mapping.MapPointer(event.x, event.y)) return false;
        mapped_ = ImVec2(static_cast<float>(event.x), static_cast<float>(event.y));
        return true;
    }

    void Draw(const Saga::WindowMetrics& host, const SagaEngine::UI::UiRuntimeContext& ui,
              const std::string& menu)
    {
        ImGui::SeparatorText("VIEWPORT");
        Swiss::Metric("Window / pixels", "%ux%u / %ux%u", host.width, host.height,
                      host.pixelWidth, host.pixelHeight);
        Swiss::Metric("UI / density", "%ux%u / %.2f px/dp", viewport.width,
                      viewport.height, viewport.Density());
        ImGui::SetNextItemWidth(158);
        ImGui::Combo("Resolution", &resolution_,
            "Live window\0" "1024 x 768\0" "1280 x 720\0" "1920 x 1080\0"
            "1920 x 1200\0" "2560 x 1440\0" "3440 x 1440\0" "3840 x 2160\0");
        ImGui::SetNextItemWidth(158);
        ImGui::Combo("DPI", &dpi_, "System\0" "100%\0" "125%\0" "150%\0" "200%\0");
        ImGui::SetNextItemWidth(158);
        ImGui::Combo("Scale mode", &mode_,
            "Native\0Fixed pixels\0Match width\0Match height\0Shortest side\0Fit\0");
        ImGui::SetNextItemWidth(158);
        ImGui::SliderFloat("UI / text", &zoom_, 0.75f, 2.0f, "%.2fx", ImGuiSliderFlags_AlwaysClamp);
        ImGui::SetNextItemWidth(158);
        ImGui::SliderFloat("Safe inset", &inset_, 0, 15, "%.0f%%", ImGuiSliderFlags_AlwaysClamp);
        ImGui::Checkbox("Element bounds", &bounds_);
        ImGui::SameLine();
        if (ImGui::Button("Reset preview"))
        {
            resolution_ = dpi_ = mode_ = 0;
            zoom_ = 1;
            inset_ = 0;
            bounds_ = false;
        }
        ImGui::SeparatorText("INSPECTION");
        const auto state = ui.Interaction();
        Swiss::Metric("Hover / focus", "%s / %s",
                      state.hoveredId.empty() ? "-" : state.hoveredId.c_str(),
                      state.focusedId.empty() ? "-" : state.focusedId.c_str());
        Swiss::Metric("Pointer", "%.0f,%.0f -> %.0f,%.0f", pointer_.x, pointer_.y, mapped_.x, mapped_.y);
        const auto stats = ui.LastRenderStats();
        Swiss::Metric("Draws / tex / geometry", "%zu / %zu / %zu", stats.drawCallCount,
                      stats.textureCount, stats.compiledGeometryCount);
        if (resolution_) Outline(viewport.SafeBounds(0), IM_COL32(140, 166, 190, 210));
        if (inset_ > 0) Outline(viewport.SafeBounds(inset_ * 0.01f), IM_COL32(245, 190, 60, 230));
        if (bounds_ && !menu.empty())
        {
            const auto screen = SagaEngine::UI::UiScreenId::FromString(menu);
            for (const char* id : {"open", "close", "text", "theme", "contrast", "back"})
                if (const auto rect = ui.ElementBounds(screen, id))
                    Outline(*rect, IM_COL32(106, 155, 255, 240));
        }
    }

private:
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
