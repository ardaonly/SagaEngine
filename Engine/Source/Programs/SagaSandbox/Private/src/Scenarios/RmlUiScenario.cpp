// SPDX-License-Identifier: MPL-2.0
#include "SagaSandbox/Core/ScenarioRegistry.h"
#include "RuntimeUiPreview.h"
#include "SagaSandbox/Render/ContourBackdrop.h"
#include "SagaSandbox/UI/SwissTechnical.h"

#include <SagaEngine/Core/Log/Log.h>
#include <SagaEngine/Render/Backend/RenderBackendFactory.h>
#include <SagaEngine/Resources/VirtualFileSystem.h>
#include <SagaEngine/UI/RuntimeUiBootstrapper.h>
#include <SagaEngine/UI/UiBackendFactory.h>
#include <SagaEngine/UI/UiTextCatalog.h>
#include <nlohmann/json.hpp>
#include "SagaSandbox/Core/SandboxInput.h"
#include <imgui.h>

#include <algorithm>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <utility>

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
        // Exercise the same explicit resource table as a packaged UI, using
        // development directories as the backing stores for this scenario.
        using namespace SagaEngine::Resources;
        auto files = std::make_shared<VirtualFileSystem>();
        const auto mount = [&](const char* name, const std::filesystem::path& path)
        {
            auto result = files->Mount(name,
                std::make_shared<NativeDirectoryVirtualFileSystemBackend>(root / path));
            if (!result.Succeeded()) LOG_ERROR("RmlUiScenario", "%s", result.diagnostic.c_str());
            return result.Succeeded();
        };
        if (!mount("/ui", "Engine/Source/Programs/SagaSandbox/Content/UI") ||
            !mount("/rows", "Engine/Content/Runtime/UI/Components") ||
            !mount("/fonts", "Engine/Content/Editor/Fonts/Inter")) return false;
        const auto catalog = files->ReadFile("/ui/messages.json");
        if (!catalog.Succeeded()) return false;
        try
        {
            messages_ = nlohmann::json::parse(catalog.bytes).get<UI::UiMessages>();
        }
        catch (const nlohmann::json::exception& error)
        {
            LOG_ERROR("RmlUiScenario", "Invalid UI catalog: %s", error.what());
            return false;
        }
        request.virtualFileSystem = std::move(files);
        request.fontPaths = {"/fonts/Inter-Regular.ttf", "/fonts/Inter-Bold.ttf"};
        request.verifiedResourcePaths = request.fontPaths;
        request.verifiedResourcePaths.emplace_back("/rows/mark.rml");
        request.verifiedResourcePaths.emplace_back("/rows/rows.rcss");
        request.verifiedResourcePaths.emplace_back("/ui/components.rcss");
        request.verifiedResourcePaths.emplace_back("/ui/swiss.rcss");
        request.verifiedResourcePaths.emplace_back("/ui/probe.rcss");
        request.verifiedResourcePaths.emplace_back("/ui/pause.dds");
        if (!metrics_->Drawable()) return false;
        preview_.Refresh(*metrics_);
        request.viewport = preview_.viewport;
        for (const char* id : {"stage", "hud", "menu", "input", "controls", "components", "contrast", "alternate"})
        {
            const auto path = std::filesystem::path("/ui") / (std::string(id) + ".rml");
            request.verifiedDocuments.emplace(id, path);
            request.verifiedResourcePaths.push_back(path);
            UI::UiScreenDescriptor screen;
            screen.screenId = UI::UiScreenId::FromString(id);
            screen.documentId = UI::UiDocumentId::FromContent(id);
            const auto& name = screen.screenId.value;
            screen.modal = name == "menu" || name == "input" || name == "controls" || name == "components";
            if (!screen.modal)
                screen.overlay = name == "hud" ? UI::UiOverlayPolicy::GameplayOnly
                                               : UI::UiOverlayPolicy::Persistent;
            if (name == "stage" || name == "hud")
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
        preview_.ResetInspector();
        ui_ = std::move(result.context);
        if (!ui_->SetAccessibility(accessibility_)) return false;
        using Action = UI::UiActionType;
        using Event = UI::UiEventType;
        if (!Bind("menu", "open", Event::Click, Action::OpenScreen, "input") ||
            !Bind("menu", "help", Event::Click, Action::OpenScreen, "controls") ||
            !Bind("menu", "close", Event::Click, Action::NavigateBack, "") ||
            !Bind("input", "back", Event::Click, Action::NavigateBack, "") ||
            !Bind("controls", "back", Event::Click, Action::NavigateBack, "") ||
            !Bind("controls", "pause", Event::Click, Action::ReturnToMenu, "menu") ||
            !Bind("components", "back", Event::Click, Action::NavigateBack, "") ||
            !Bind("components", "theme", Event::Click, Action::EmitNamedAction, "") ||
            !Bind("input", "theme", Event::Click, Action::EmitNamedAction, "") ||
            !Bind("input", "contrast", Event::Click, Action::EmitNamedAction, "") ||
            !Bind("input", "text", Event::TextChanged, Action::EmitNamedAction, ""))
            return false;
        if (!input_ || !BindPreview()) return false;
        if (!ui_->Screens().ShowScreen(UI::UiScreenId::FromString("menu")).Succeeded())
            return false;
        return ui_->Update(0);
    }

    void OnUpdate(float dt, uint64_t) override
    {
        if (!ui_) return;
        const bool active = metrics_->Drawable() && (!focused_ || *focused_);
        if (active && preview_.ApplyReload(*ui_) && !ui_->Update(0))
            return;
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
        options.navigateBackOnEscape = true;
        options.gamepadNavigation = true;
        options.gamepadShortcut = [this](Input::GamepadButton button)
        {
            const auto stack = ui_->Screens().MenuStack();
            if (button == Input::GamepadButton::North && !stack.empty())
            {
                ToggleControls();
                return true;
            }
            if (button != Input::GamepadButton::Start) return false;
            if (stack.empty()) (void)ui_->Screens().ShowScreen(UI::UiScreenId::FromString("menu"));
            else (void)ui_->NavigateBack();
            return true;
        };
        options.shortcut = [this](Input::KeyCode key)
        {
            if (key == Input::KeyCode::F4)
            {
                turkish_ = !turkish_;
                return true;
            }
            if (key == Input::KeyCode::F1) return true; // Host HUD toggle.
            const auto stack = ui_->Screens().MenuStack();
            if (key == Input::KeyCode::F6)
            {
                if (!stack.empty() && stack.back().value == "components") (void)ui_->NavigateBack();
                else (void)ui_->Screens().ShowScreen(UI::UiScreenId::FromString("components"));
                return true;
            }
            if (key == Input::KeyCode::F3 && !stack.empty())
            {
                ToggleControls();
                return true;
            }
            if (key == Input::KeyCode::Escape && !stack.empty()) return false;
            if (key != Input::KeyCode::F2 && key != Input::KeyCode::Escape) return false;
            if (stack.empty()) (void)ui_->Screens().ShowScreen(UI::UiScreenId::FromString("menu"));
            return true;
        };
        const auto& routed = ui_->RouteInputFrame(input_->frame, options);
        gamepad_ = routed.gamepadActive;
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
            preview_.ObserveAction(action);
            if (action.actionId.value == "theme") SetDark(!dark_);
            if (action.actionId.value == "contrast")
            {
                SetBackground("contrast", contrast_);
                ++activations_;
            }
            if (action.actionId.value == "text") text_ = action.sourceEvent.text;
        }
        for (const auto& key : routed.gameplay.keys)
            if (key.code == Input::KeyCode::Space && key.pressed && !key.repeat)
                CycleBackground();
        for (const auto& button : routed.gameplay.gamepadButtons)
            if (button.button == Input::GamepadButton::South && button.pressed)
                CycleBackground();
        delta_ = dt;
    }

    void OnRenderGameUI(uint32_t width, uint32_t height) override
    {
        if (!ui_) return;
        if (!width || !height) return;
        if (backdrop_ && !solid_ && !alternate_ && !contrast_ &&
            !backdrop_->Draw(static_cast<float>(preview_.viewport.width),
                             static_cast<float>(preview_.viewport.height), dark_))
        {
            backdrop_.reset();
            SetBackground("stage", solid_);
        }
        if (!ui_->Update(delta_))
        {
            const auto& report = ui_->LastBindingReport();
            if (rendered_) LOG_WARN("RmlUiScenario", "UI binding failed for %s on %s",
                                    report.source.name.c_str(), report.screen.value.c_str());
            rendered_ = false;
            return;
        }
        const bool ok = ui_->Render();
        if (!ok && rendered_) LOG_WARN("RmlUiScenario", "Game UI overlay submission failed.");
        rendered_ = ok;
    }

    void OnRenderDebugUI() override
    {
        if (!ui_) return;
        const auto stack = ui_->Screens().MenuStack();
        const std::string_view menu = stack.empty() ? std::string_view{} : stack.back().value;
        if (preview_.Begin(*ui_, rendered_))
        {
            if (preview_.InspectingInput())
            {
                preview_.ShowInspector(*ui_, menu);
                Swiss::Section("Menu stack");
                if (stack.empty()) ImGui::TextDisabled("Gameplay");
                for (std::size_t i = 0; i < stack.size(); ++i)
                    Swiss::Metric(stack[i].value.c_str(), "%s", i + 1 == stack.size() ? "Active" : "Covered");
                preview_.ShowInput(*ui_);
                Swiss::Metric("Keyboard", "%s", keyboard_);
                Swiss::Metric("Mouse", "%s", mouse_);
                Swiss::Metric("Hints", "%s", gamepad_ ? "Gamepad" : "Keyboard");
                Swiss::Section("Data bindings");
                const auto& report = ui_->LastBindingReport();
                Swiss::Metric("Sources read", "%zu", report.sourceReads);
                Swiss::Metric("Text updates", "%zu", report.textWrites);
                Swiss::Metric("Deferred fields", "%zu", report.deferred);
                Swiss::Section("Input events");
                Swiss::Metric("Contrast changes", "%u", activations_);
                Swiss::Metric("Background changes", "%u", gameplayPresses_);
                ImGui::TextDisabled("Session note");
                ImGui::TextWrapped("%s", text_.empty() ? "-" : text_.c_str());
            }
            else
            {
                if (preview_.ChooseDarkTheme(dark_)) SetDark(!dark_);
                if (ImGui::Button(turkish_ ? "Language   TR   [F4]" : "Language   EN   [F4]"))
                    turkish_ = !turkish_;
                auto next = accessibility_;
                int scale = static_cast<int>(next.textScale);
                Swiss::Choice("Text size", scale, {"100%", "125%", "150%"});
                next.textScale = static_cast<UI::UiTextScale>(scale);
                Swiss::Toggle("High contrast", next.highContrast);
                Swiss::Toggle("Reduce motion", next.reducedMotion);
                if (next != accessibility_ && ui_->SetAccessibility(next))
                    accessibility_ = next;
                Swiss::Metric("Screen", "%s", menu.empty() ? "HUD" :
                              menu == "components" ? "Components" : menu == "input" ? "Settings" :
                              menu == "controls" ? "Controls" : "Pause");
                ImGui::TextDisabled("F6   Components");
                preview_.ShowViewport(*metrics_);
                if (!menu.empty()) ImGui::TextDisabled(gamepad_ ? "Y   Controls" : "F3   Controls");
            }
        }
        preview_.End();
        preview_.ShowGuides(*ui_, menu);
    }

    void OnShutdown() override
    {
        input_ = nullptr;
        focused_ = nullptr;
        backdrop_.reset();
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
        if (!ui_->RegisterActionBinding(binding).Succeeded()) return false;
        preview_.Track(screen, element);
        return true;
    }

    void ToggleControls()
    {
        if (ui_->Screens().MenuStack().back().value == "controls") (void)ui_->NavigateBack();
        else (void)ui_->Screens().ShowScreen(UI::UiScreenId::FromString("controls"));
    }

    void CycleBackground()
    {
        ++gameplayPresses_;
        if (contrast_) SetBackground("contrast", contrast_);
        else if (solid_)
        {
            if (!backdrop_) backdrop_ = std::make_unique<Render::ContourBackdrop>(*overlay_);
            SetBackground("stage", solid_);
        }
        else if (!alternate_) SetBackground("alternate", alternate_);
        else
        {
            SetBackground("alternate", alternate_);
            SetBackground("stage", solid_);
        }
    }

    void SetDark(bool dark)
    {
        if (!ui_->SetColorScheme(dark ? UI::UiColorScheme::Dark : UI::UiColorScheme::Light))
            return;
        dark_ = dark;
        ui_->Update(0);
    }

    std::string Translate(const std::string& key) const
    {
        const UI::UiTextCatalogView catalog{messages_, "en"};
        const auto result = catalog.Resolve(key, turkish_ ? "tr" : "en");
        return result.status == UI::UiTextStatus::Missing ? key : std::string(result.text);
    }

    bool BindPreview()
    {
        UI::UiBindingSet bindings;
        bindings.read = [this](const UI::UiDataKey& key) -> std::optional<UI::UiDataValue>
        {
            if (key.scope == "text") return Translate(key.name);
            if (key.name == "backKey") return std::string(gamepad_ ? "B" : "ESC");
            if (key.name == "pauseKey") return std::string(gamepad_ ? "START" : "ESC");
            if (key.name == "controlsKey") return std::string(gamepad_ ? "Y" : "F3");
            if (key.name == "cycleKey") return gamepad_ ? std::string("A") : Translate("choice/SPACE");
            if (key.name == "moveKey") return gamepad_ ? std::string("D-PAD") : Translate("choice/ARROWS");
            if (key.name == "confirmKey") return std::string(gamepad_ ? "A" : "ENTER");
            if (key.name == "scheme") return Translate(dark_ ? "choice/Dark" : "choice/Light");
            if (key.name == "surface")
                return Translate(contrast_ ? "choice/Black" : alternate_ ? "choice/Slate" :
                                 solid_ ? "choice/Solid" : "choice/Terrain");
            return std::nullopt;
        };
        const auto settings = UI::UiScreenId::FromString("input");
        const auto controls = UI::UiScreenId::FromString("controls");
        const auto hud = UI::UiScreenId::FromString("hud");
        bindings.text = {
            {UI::UiScreenId::FromString("menu"), "back-key", {"preview", "backKey"}},
            {UI::UiScreenId::FromString("menu"), "help-key", {"preview", "controlsKey"}},
            {settings, "back-key", {"preview", "backKey"}},
            {controls, "back-key", {"preview", "backKey"}},
            {controls, "move-key", {"preview", "moveKey"}},
            {controls, "confirm-key", {"preview", "confirmKey"}},
            {controls, "pause-key", {"preview", "pauseKey"}},
            {controls, "controls-key", {"preview", "controlsKey"}},
            {controls, "cycle-key", {"preview", "cycleKey"}},
            {hud, "pause-key", {"preview", "pauseKey"}},
            {hud, "cycle-key", {"preview", "cycleKey"}},
            {settings, "scheme", {"preview", "scheme"}},
            {settings, "surface", {"preview", "surface"}},
            {hud, "surface", {"preview", "surface"}}
        };
        for (const auto& [key, translations] : messages_)
        {
            const auto slash = key.find('/');
            if (slash == key.npos || !translations.contains("en"))
            {
                LOG_ERROR("RmlUiScenario", "Invalid or untranslated UI key: %s", key.c_str());
                return false;
            }
            if (key.starts_with("choice/")) continue;
            bindings.text.push_back({UI::UiScreenId::FromString(key.substr(0, slash)),
                                     key.substr(slash + 1), {"text", key}});
        }
        for (const auto& b : bindings.text)
            preview_.Track(b.screen.value, b.element,
                           b.source.scope + "/" + b.source.name);
        return ui_->SetBindings(std::move(bindings));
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
    std::unique_ptr<Render::ContourBackdrop> backdrop_;
    std::string text_;
    unsigned activations_ = 0;
    unsigned gameplayPresses_ = 0;
    UI::UiMessages messages_;
    UI::UiAccessibilityPreferences accessibility_;
    bool turkish_ = false;
    bool dark_ = false;
    bool contrast_ = false;
    bool alternate_ = false;
    bool solid_ = true;
    float delta_ = 0;
    const bool* focused_ = nullptr;
    bool gamepad_ = false;
    const char* keyboard_ = "-";
    const char* mouse_ = "-";
    bool rendered_ = true;
};
SAGA_SANDBOX_REGISTER_SCENARIO(RmlUiScenario);
} // namespace
} // namespace SagaSandbox
