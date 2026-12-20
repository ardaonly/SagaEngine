// SPDX-License-Identifier: MPL-2.0
#pragma once

#include <SagaEngine/Platform/IWindow.h>
#include <SagaEngine/UI/RuntimeUiBootstrapper.h>
#include "SagaSandbox/UI/SwissTechnical.h"
#include <imgui.h>
#include <map>
#include <string>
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
        constexpr float rail = 38.f;
        constexpr auto flags = ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoMove |
            ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoSavedSettings |
            ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoFocusOnAppearing;
        ImGui::PushFont(Swiss::Font(Swiss::Face::Data));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {10, 5});
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, {9, 4});
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {6, 4});
        ImGui::SetNextWindowPos({vp.Pos.x, vp.Pos.y + vp.Size.y - rail});
        ImGui::SetNextWindowSize({vp.Size.x, rail});
        if (ImGui::Begin("Runtime tools###SagaRuntimeRail", nullptr, flags |
                         ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse))
        {
            if (vp.Size.x >= 480)
            {
                ImGui::AlignTextToFramePadding();
                ImGui::TextUnformatted("> SAGA.DBG");
                ImGui::SameLine(0, 16);
            }
            ToolButton("Frame", Tool::Frame);
            ImGui::SameLine();
            ToolButton("Input", Tool::Input);
            ImGui::SameLine();
            ToolButton("View", Tool::View);
            if (!rendered)
            {
                ImGui::SameLine();
                ImGui::TextUnformatted("Overlay unavailable");
            }
            else
            {
                const auto& stats = ui.LastRenderStats();
                if (vp.Size.x >= 720)
                {
                    ImGui::SameLine(0, 18);
                    ImGui::TextDisabled("Draw %zu   Tex %zu   Geo %zu",
                        static_cast<std::size_t>(stats.drawCallCount),
                        static_cast<std::size_t>(stats.textureCount),
                        static_cast<std::size_t>(stats.compiledGeometryCount));
                }
                if (vp.Size.x >= 970)
                {
                    const auto state = ui.Interaction();
                    ImGui::SameLine(0, 18);
                    ImGui::Text("Focus  %s", state.focusedId.empty() ? "-" : state.focusedId.c_str());
                }
                if (vp.Size.x >= 580)
                {
                    ImGui::SameLine();
                    ImGui::SetCursorPosX(vp.Size.x - 135);
                    ImGui::TextDisabled("%u x %u", viewport.width, viewport.height);
                }
            }
        }
        ImGui::End();
        ImGui::PopStyleVar(3);
        ImGui::PopFont();

        if (tool_ == Tool::None) return false;
        const float space = (std::max)(vp.Size.y - Swiss::BarHeight() - rail - 8, 32.f);
        const float height = (std::min)(space, tool_ == Tool::Frame ? 128.f : 460.f);
        ImGui::SetNextWindowPos({vp.Pos.x, vp.Pos.y + vp.Size.y - rail - height});
        ImGui::SetNextWindowSize({(std::min)(vp.Size.x, 320.f), height});
        ImGui::PushFont(Swiss::Font(Swiss::Face::Data));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {14, 10});
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, {8, 5});
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {6, 5});
        if (!ImGui::Begin("Runtime UI###SagaRuntimeInspector", nullptr, flags)) return false;
        if (tool_ == Tool::Frame)
        {
            ImGui::TextDisabled("RUNTIME UI / FRAME");
            ShowCounters(ui.LastRenderStats());
            return false;
        }
        return true;
    }

    void End() const
    {
        if (tool_ == Tool::None) return;
        ImGui::End();
        ImGui::PopStyleVar(3);
        ImGui::PopFont();
    }

    bool InspectingInput() const { return tool_ == Tool::Input; }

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

    void ResetInspector()
    {
        screens_.clear();
        pending_.clear();
        result_.clear();
    }

    void Track(const std::string& screen, const std::string& id,
               const std::string& key = "-")
    {
        screens_[screen].fields[id].binding = key;
    }

    void ObserveAction(const SagaEngine::UI::UiNamedAction& action)
    {
        const auto& e = action.sourceEvent;
        const auto s = screens_.find(e.screenId.value);
        if (s == screens_.end()) return;
        const auto field = s->second.fields.find(e.elementId.value);
        if (field != s->second.fields.end())
            field->second.last = action.actionId.value;
    }

    bool ApplyReload(SagaEngine::UI::UiRuntimeContext& ui)
    {
        if (pending_.empty()) return false;
        auto& screens = ui.Screens();
        const auto stack = screens.MenuStack();
        const bool ok = !stack.empty() &&
            stack.back().value == pending_ &&
            screens.ReloadActiveMenu();

        result_ = pending_ + (ok ? " reloaded" : " reload rejected");
        pending_.clear();
        return ok;
    }

    void ShowInspector(const SagaEngine::UI::UiRuntimeContext& ui,
                       std::string_view menu)
    {
        if (!ImGui::CollapsingHeader("Element inspector")) return;

        const std::string screen(menu.empty() ? "hud" : menu);

        if (!menu.empty() && ImGui::Button("Reload active menu"))
            pending_ = screen;

        if (!result_.empty())
            ImGui::TextWrapped("%s", result_.c_str());

        auto& data = screens_[screen];
        auto& id = data.selected;

        if (ImGui::BeginCombo("##element",
            id.empty() ? "Choose element" : id.c_str()))
        {
            for (const auto& item : data.fields)
                if (ImGui::Selectable(item.first.c_str(), id == item.first))
                    id = item.first;
            ImGui::EndCombo();
        }

        if (id.empty()) return;

        const auto& field = data.fields.at(id);
        ImGui::TextWrapped("/ui/%s.rml#%s", screen.c_str(), id.c_str());
        ImGui::TextWrapped("Binding  %s", field.binding.c_str());
        ImGui::TextWrapped("Last named action  %s", field.last.c_str());

        if (const auto r = ui.ElementBounds(
            SagaEngine::UI::UiScreenId::FromString(screen), id))
        {
            Swiss::Metric("Position px", "%.1f, %.1f", r->x, r->y);
            Swiss::Metric("Size px", "%.1f x %.1f", r->width, r->height);
            Outline(*r, IM_COL32(255, 190, 72, 255));
        }
        else ImGui::TextDisabled("No visible bounds");
    }

    void ShowGuides(const SagaEngine::UI::UiRuntimeContext& ui, std::string_view menu) const
    {
        if (resolution_) Outline(viewport.SafeBounds(0), IM_COL32(140, 166, 190, 210));
        if (inset_ > 0) Outline(viewport.SafeBounds(inset_ * 0.01f), IM_COL32(245, 190, 60, 230));
        if (bounds_ && !menu.empty())
        {
            const auto screen = SagaEngine::UI::UiScreenId::FromString(std::string(menu));
            for (const char* id : {"open", "close", "help", "text", "theme", "contrast", "back", "pause"})
                if (const auto rect = ui.ElementBounds(screen, id))
                    Outline(*rect, IM_COL32(106, 155, 255, 240));
        }
    }

private:
    struct Field
    {
        std::string binding = "-", last = "-";
    };

    struct Screen
    {
        std::map<std::string, Field> fields;
        std::string selected;
    };

    std::map<std::string, Screen> screens_;
    std::string pending_, result_;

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

    enum class Tool { None, Frame, Input, View };
    Tool tool_ = Tool::None;

    void ToolButton(const char* label, Tool tool)
    {
        if (ImGui::Button(label)) tool_ = tool_ == tool ? Tool::None : tool;
        if (tool_ == tool)
        {
            const auto lo = ImGui::GetItemRectMin();
            const auto hi = ImGui::GetItemRectMax();
            ImGui::GetWindowDrawList()->AddRectFilled({lo.x, hi.y - 2.f}, hi,
                ImGui::GetColorU32(ImGuiCol_ButtonActive));
        }
    }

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
