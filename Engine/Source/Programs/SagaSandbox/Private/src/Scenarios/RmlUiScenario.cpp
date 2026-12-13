// SPDX-License-Identifier: MPL-2.0
#include "SagaSandbox/Core/ScenarioRegistry.h"
#include "RuntimeUiPreview.h"
#include "SagaSandbox/UI/SwissTechnical.h"

#include <SagaEngine/Core/Log/Log.h>
#include <SagaEngine/Render/Backend/RenderBackendFactory.h>
#include <SagaEngine/UI/RuntimeUiBootstrapper.h>
#include <SagaEngine/UI/UiBackendFactory.h>
#include "SagaSandbox/Core/SandboxInput.h"
#include <imgui.h>

#include <algorithm>
#include <filesystem>

namespace SagaSandbox
{
namespace
{
namespace UI = SagaEngine::UI;
namespace Input = SagaEngine::Input;
namespace RB = SagaEngine::Render::Backend;

// The host and its ImGui adapter own the shared renderer. The runtime UI
// releases its own textures without tearing down the host's overlay pipeline.
class BorrowedOverlay final : public RB::IRenderOverlaySubmission
{
public:
    BorrowedOverlay(RB::IRenderOverlaySubmission& owner, const RuntimeUiPreview& preview,
                    const Saga::WindowMetrics& metrics)
        : owner_(owner), preview_(preview), metrics_(metrics) {}
    RB::RenderOverlaySubmissionResult InitializeOverlay() override
    {
        return owner_.InitializeOverlay();
    }
    RB::RenderOverlayTextureHandle CreateOverlayTextureResource(
        const RB::RenderOverlayTextureDesc& desc, const std::uint8_t* pixels) override
    {
        return owner_.CreateOverlayTextureResource(desc, pixels);
    }
    void DestroyOverlayTextureResource(RB::RenderOverlayTextureHandle texture) override
    {
        owner_.DestroyOverlayTextureResource(texture);
    }
    RB::RenderOverlaySubmissionResult SubmitOverlayFrame(const RB::RenderOverlayFrame& frame) override
    {
        const auto& map = preview_.mapping;
        if (map.fit == 1 && map.left == 0 && map.top == 0)
            return owner_.SubmitOverlayFrame(frame);

        // A preset changes the projection and scissor transform only. Never
        // resize the host swap chain or apply simulated DPI to ImGui.
        auto fitted = frame;
        fitted.displayPos[0] = -map.left / map.fit;
        fitted.displayPos[1] = -map.top / map.fit;
        fitted.displaySize[0] = metrics_.pixelWidth / map.fit;
        fitted.displaySize[1] = metrics_.pixelHeight / map.fit;
        fitted.framebufferScale[0] = fitted.framebufferScale[1] = map.fit;
        return owner_.SubmitOverlayFrame(fitted);
    }
    void ShutdownOverlay() override {}
private:
    RB::IRenderOverlaySubmission& owner_;
    const RuntimeUiPreview& preview_;
    const Saga::WindowMetrics& metrics_;
};

class RmlUiScenario final : public IScenario
{
public:
    static constexpr ScenarioDescriptor kDescriptor{
        "rml_ui", "Saga Runtime UI", "UI", "Exercise in-game menus, focus and UTF-8 text input."};
    const ScenarioDescriptor& GetDescriptor() const noexcept override { return kDescriptor; }

    void OnAttach(const ScenarioContext& ctx) override
    {
        input_ = ctx.input;
        metrics_ = ctx.metrics;
        focused_ = ctx.inputFocused;
        if (!metrics_) return;
        if (auto* port = dynamic_cast<RB::IRenderOverlaySubmission*>(ctx.renderBackend))
            overlay_ = std::make_unique<BorrowedOverlay>(*port, preview_, *metrics_);
    }

    bool OnInit() override
    {
        if (!overlay_)
        {
            LOG_ERROR("RmlUiScenario", "A window and a graphics overlay are required.");
            return false;
        }
        const std::filesystem::path root = SAGA_SANDBOX_SOURCE_ROOT;
        UI::UiRuntimeBootstrapRequest request;
        request.backend = UI::Backends::CreateRmlUiUiBackend();
        request.overlaySubmission = overlay_.get();
        request.contextName = "SandboxRuntimeUI";
        request.contentRoot = root / "Engine/Source/Programs/SagaSandbox/Content";
        const auto fonts = root / "Engine/Content/Editor/Fonts/Inter";
        request.fontPaths = {fonts / "Inter-Regular.ttf", fonts / "Inter-Bold.ttf"};
        if (!metrics_->Drawable()) return false;
        preview_.Refresh(*metrics_);
        request.viewport = preview_.viewport;
        for (const char* id : {"stage", "hud", "menu", "input", "contrast", "alternate"})
        {
            UI::UiScreenDescriptor screen;
            screen.screenId = UI::UiScreenId::FromString(id);
            screen.documentId = UI::UiDocumentId::FromContent(id);
            screen.modal = screen.screenId.value == "menu" || screen.screenId.value == "input";
            if (screen.screenId.value == "hud" || screen.screenId.value == "stage")
            {
                screen.loadPolicy = UI::UiScreenLoadPolicy::Preload;
                screen.showOnLoad = true;
            }
            request.screens.push_back(std::move(screen));
        }
        auto result = UI::BootstrapRuntimeUi(std::move(request));
        if (!result.context)
        {
            for (const auto& diagnostic : result.diagnostics)
                LOG_ERROR("RmlUiScenario", "%s", diagnostic.message.c_str());
            return false;
        }
        ui_ = std::move(result.context);
        using Action = UI::UiActionType;
        using Event = UI::UiEventType;
        if (!Bind("menu", "open", Event::Click, Action::OpenScreen, "input") ||
            !Bind("menu", "close", Event::Click, Action::CloseScreen, "menu") ||
            !Bind("input", "back", Event::Click, Action::CloseScreen, "input") ||
            !Bind("input", "theme", Event::Click, Action::EmitNamedAction, "") ||
            !Bind("input", "contrast", Event::Click, Action::EmitNamedAction, "") ||
            !Bind("input", "text", Event::TextChanged, Action::EmitNamedAction, ""))
            return false;
        if (!input_) return false;
        if (!ui_->Screens().ShowScreen(UI::UiScreenId::FromString("menu")).Succeeded())
            return false;
        ui_->Update(0);
        return true;
    }

    void OnUpdate(float dt, uint64_t) override
    {
        if (!ui_) return;
        const bool active = metrics_->Drawable() && (!focused_ || *focused_);
        if (active && preview_.Refresh(*metrics_))
        {
            ui_->SetViewport(preview_.viewport);
            ui_->Update(0); // Hit testing must use this frame's geometry.
        }
        UI::UiInputFrameOptions options;
        options.mapping = preview_.mapping;
        options.focused = active;
        options.hostMouse = input_->mouseCaptured;
        options.hostKeyboard = input_->keyboardCaptured;
        options.shortcut = [this](Input::KeyCode key)
        {
            if (key == Input::KeyCode::F1) return true; // Host HUD toggle.
            if (key != Input::KeyCode::F2 && key != Input::KeyCode::Escape) return false;
            if (ui_->Screens().MenuStack().empty())
                (void)ui_->Screens().ShowScreen(UI::UiScreenId::FromString("menu"));
            else if (key == Input::KeyCode::Escape)
                (void)ui_->NavigateBack();
            return true;
        };
        const auto& routed = ui_->RouteInputFrame(input_->frame, options);
        input_->runtimeText = routed.wantsTextInput;
        if (routed.dispatchFailures)
            LOG_WARN("RmlUiScenario", "%zu input dispatch failures.", routed.dispatchFailures);
        const auto& capture = ui_->InputRouter().CaptureState();
        keyboard_ = !active ? "Inactive" : options.hostKeyboard ? "Debug" :
            routed.wantsTextInput ? "Text" : capture.keyboardCaptured ? "Menu" : "Game";
        mouse_ = !active ? "Inactive" : options.hostMouse ? "Debug" :
            capture.mouseCaptured ? "Menu" : "Game";
        if (!active) return;
        if (routed.lastPointer) preview_.ObservePointer(*routed.lastPointer);
        for (const auto& action : ui_->DrainNamedActions())
        {
            if (action.actionId.value == "theme") SetDark(!dark_);
            if (action.actionId.value == "contrast")
            {
                SetBackground("contrast", contrast_);
                UpdateThemeLabel();
                ++activations_;
            }
            if (action.actionId.value == "text") text_ = action.sourceEvent.text;
        }
        for (const auto& key : routed.gameplay.keys)
        {
            if (key.code == Input::KeyCode::Space && key.pressed && !key.repeat)
            {
                ++gameplayPresses_;
                SetBackground("alternate", alternate_);
            }
        }
        const auto stack = ui_->Screens().MenuStack();
        const bool settings = !stack.empty() && stack.back().value == "input";
        if (settings && !settingsOpen_) UpdateThemeLabel();
        settingsOpen_ = settings;
        delta_ = dt;
    }

    void OnRenderGameUI(uint32_t width, uint32_t height) override
    {
        if (!ui_) return;
        if (!width || !height) return;
        ui_->Update(delta_);
        const bool ok = ui_->Render();
        if (!ok && rendered_) LOG_WARN("RmlUiScenario", "Game UI overlay submission failed.");
        rendered_ = ok;
    }

    void OnRenderDebugUI() override
    {
        if (!ui_) return;
        const auto* vp = ImGui::GetMainViewport();
        ImGui::SetNextWindowPos(ImVec2(vp->Pos.x + 16, vp->Pos.y + ImGui::GetFrameHeight() + 16), ImGuiCond_FirstUseEver);
        const float freeHeight = vp->Size.y - ImGui::GetFrameHeight() - 32.f;
        ImGui::SetNextWindowSize(ImVec2(360, std::clamp(freeHeight, 200.f, 656.f)),
                                 ImGuiCond_FirstUseEver);
        const bool compact = vp->Size.x < 820.f;
        if (compact != compact_)
        {
            ImGui::SetNextWindowCollapsed(compact);
            compact_ = compact;
        }
        if (ImGui::Begin("RUNTIME UI###SagaRuntimeDiagnostics"))
        {
            ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(8, 5));
            const auto stack = ui_->Screens().MenuStack();
            const auto stats = ui_->LastRenderStats();
            if (ImGui::BeginTable("##overlay", 3, ImGuiTableFlags_SizingStretchSame))
            {
                ImGui::TableNextColumn();
                ImGui::TextDisabled("DRAWS");
                ImGui::TableNextColumn();
                ImGui::TextDisabled("TEXTURES");
                ImGui::TableNextColumn();
                ImGui::TextDisabled("GEOMETRY");
                for (const auto value : {stats.drawCallCount, stats.textureCount, stats.compiledGeometryCount})
                {
                    ImGui::TableNextColumn();
                    ImGui::Text("%zu", static_cast<std::size_t>(value));
                }
                ImGui::EndTable();
            }
            Swiss::Section("APPEARANCE");
            Swiss::Field("Theme");
            int theme = dark_ ? 1 : 0;
            if (ImGui::Combo("##theme", &theme, "Swiss Light\0Swiss Dark\0"))
                SetDark(theme != 0);
            Swiss::Metric("Screen", "%s", stack.empty() ? "HUD" : stack.back().value.c_str());
            Swiss::Metric("Submission", "%s", rendered_ ? "OK" : "Unavailable");
            preview_.Draw(*metrics_, *ui_, stack.empty() ? "" : stack.back().value);
            Swiss::Metric("Keyboard / mouse", "%s / %s", keyboard_, mouse_);
            if (ImGui::CollapsingHeader("Input events"))
            {
                Swiss::Metric("Contrast toggles", "%u", activations_);
                Swiss::Metric("Gameplay key presses", "%u", gameplayPresses_);
                ImGui::TextDisabled("Text input");
                ImGui::TextWrapped("%s", text_.empty() ? "-" : text_.c_str());
            }
            ImGui::PopStyleVar();
        }
        ImGui::End();
    }

    void OnShutdown() override
    {
        input_ = nullptr;
        settingsOpen_ = false;
        focused_ = nullptr;
        ui_.reset();
        overlay_.reset();
        metrics_ = nullptr;
    }

private:
    bool Bind(const char* screen, const char* element, UI::UiEventType event,
              UI::UiActionType type, const char* target)
    {
        UI::UiActionBinding binding;
        binding.screenId = UI::UiScreenId::FromString(screen);
        binding.elementId = UI::UiElementId::FromString(element);
        binding.eventType = event;
        binding.actionType = type;
        binding.actionId = UI::UiActionId::FromString(element);
        binding.targetScreenId = UI::UiScreenId::FromString(target);
        return ui_->RegisterActionBinding(binding).Succeeded();
    }

    void SetDark(bool dark)
    {
        if (!ui_->SetColorScheme(dark ? UI::UiColorScheme::Dark : UI::UiColorScheme::Light))
            return;
        dark_ = dark;
        UpdateThemeLabel();
        ui_->Update(0);
    }

    void UpdateThemeLabel()
    {
        const auto screen = UI::UiScreenId::FromString("input");
        if (!UI::IsValid(ui_->Screens().LoadedDocument(screen))) return;
        (void)ui_->SetElementText(screen, "theme", dark_ ? "Use light theme" : "Use dark theme");
        (void)ui_->SetElementText(screen, "contrast",
                                  contrast_ ? "Restore backdrop" : "Black backdrop");
    }

    void SetBackground(const char* name, bool& visible)
    {
        const auto id = UI::UiScreenId::FromString(name);
        const auto result = visible ? ui_->Screens().HideScreen(id) : ui_->Screens().ShowScreen(id);
        if (result.Succeeded()) visible = !visible;
        else LOG_WARN("RmlUiScenario", "%s", result.message.c_str());
    }

    SandboxInput* input_ = nullptr;
    const Saga::WindowMetrics* metrics_ = nullptr;
    RuntimeUiPreview preview_;
    std::unique_ptr<BorrowedOverlay> overlay_;
    std::unique_ptr<UI::UiRuntimeContext> ui_;
    std::string text_;
    unsigned activations_ = 0;
    unsigned gameplayPresses_ = 0;
    bool dark_ = false;
    bool contrast_ = false;
    bool alternate_ = false;
    float delta_ = 0;
    const bool* focused_ = nullptr;
    const char* keyboard_ = "-";
    const char* mouse_ = "-";
    bool compact_ = false;
    bool settingsOpen_ = false;
    bool rendered_ = true;
};
SAGA_SANDBOX_REGISTER_SCENARIO(RmlUiScenario);
} // namespace
} // namespace SagaSandbox
