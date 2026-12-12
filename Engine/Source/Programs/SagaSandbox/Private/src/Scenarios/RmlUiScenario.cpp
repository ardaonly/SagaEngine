// SPDX-License-Identifier: MPL-2.0
#include "SagaSandbox/Core/ScenarioRegistry.h"

#include <SagaEngine/Core/Log/Log.h>
#include <SagaEngine/Render/Backend/RenderBackendFactory.h>
#include <SagaEngine/UI/RuntimeUiBootstrapper.h>
#include <SagaEngine/UI/UiBackendFactory.h>
#include <SagaEngine/Input/Backends/IPlatformInputBackend.h>
#include <imgui.h>

#include <cstring>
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
    explicit BorrowedOverlay(RB::IRenderOverlaySubmission& owner) : owner_(owner) {}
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
        return owner_.SubmitOverlayFrame(frame);
    }
    void ShutdownOverlay() override {}
private:
    RB::IRenderOverlaySubmission& owner_;
};

class RmlUiScenario final : public IScenario
{
public:
    static constexpr ScenarioDescriptor kDescriptor{
        "rml_ui", "Saga Runtime UI", "UI", "Exercise in-game menus, focus and UTF-8 text input."};
    const ScenarioDescriptor& GetDescriptor() const noexcept override { return kDescriptor; }

    void OnAttach(const ScenarioContext& ctx) override
    {
        if (auto* port = dynamic_cast<RB::IRenderOverlaySubmission*>(ctx.renderBackend))
            overlay_ = std::make_unique<BorrowedOverlay>(*port);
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
        request.fontPaths = {root / "Samples/StarterArena/Content/UI/ThirdParty/DejaVu/DejaVuSans.ttf"};
        request.viewport = {800, 500, 1.0f};
        for (const char* id : {"hud", "menu", "input", "contrast", "alternate"})
        {
            UI::UiScreenDescriptor screen;
            screen.screenId = UI::UiScreenId::FromString(id);
            screen.documentId = UI::UiDocumentId::FromContent(id);
            screen.modal = screen.screenId.value == "menu" || screen.screenId.value == "input";
            if (screen.screenId.value == "hud")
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
            !Bind("input", "contrast", Event::Click, Action::EmitNamedAction, "") ||
            !Bind("input", "text", Event::TextChanged, Action::EmitNamedAction, ""))
            return false;
        input_ = SagaEngine::Platform::CreateSDLInputBackend();
        if (!input_ || !input_->Initialize())
        {
            LOG_ERROR("RmlUiScenario", "Could not initialize Saga input.");
            return false;
        }
        // Discard the launcher click and stale keys before the menu opens.
        input_->PollRawEvents(frame_);
        frame_.desktopOrder.emplace();
        return ui_->Screens().ShowScreen(UI::UiScreenId::FromString("menu")).Succeeded();
    }

    void OnUpdate(float dt, uint64_t) override
    {
        if (!ui_) return;
        input_->PollRawEvents(frame_);
        for (const auto& event : *frame_.desktopOrder)
        {
            ProcessInput(event);
            // Apply menu changes before the next event in this same frame.
            for (const auto& result : ui_->DispatchUiEvents())
            {
                if (!result.Succeeded())
                    LOG_WARN("RmlUiScenario", "%s", result.message.c_str());
            }
            for (const auto& action : ui_->DrainNamedActions())
            {
                if (action.actionId.value == "contrast")
                {
                    SetBackground("contrast", contrast_);
                    ++activations_;
                }
                if (action.actionId.value == "text") text_ = action.sourceEvent.text;
            }
        }
        const auto stack = ui_->Screens().MenuStack();
        const bool editing = !stack.empty() && stack.back().value == "input";
        if (editing != editing_)
        {
            input_->SetTextInputEnabled(editing);
            editing_ = editing;
        }
        delta_ = dt;
    }

    void OnRenderGameUI(uint32_t width, uint32_t height) override
    {
        if (!ui_) return;
        if (width != width_ || height != height_)
        {
            ui_->SetViewport({width, height, 1.0f});
            width_ = width;
            height_ = height;
        }
        ui_->Update(delta_);
        const bool ok = ui_->Render();
        if (!ok && rendered_) LOG_WARN("RmlUiScenario", "Game UI overlay submission failed.");
        rendered_ = ok;
    }

    void OnRenderDebugUI() override
    {
        if (!ui_) return;
        ImGui::SetNextWindowPos(ImVec2(18, 70), ImGuiCond_FirstUseEver);
        if (ImGui::Begin("Saga Runtime UI diagnostics"))
        {
            const auto stack = ui_->Screens().MenuStack();
            ImGui::Text("Active menu: %s", stack.empty() ? "(HUD)" : stack.back().value.c_str());
            ImGui::Text("Draw submission: %s", rendered_ ? "OK" : "Unavailable");
            ImGui::Text("Contrast toggles: %u", activations_);
            ImGui::Text("Gameplay key presses: %u", gameplayPresses_);
            ImGui::Text("Text input: %s", text_.c_str());
        }
        ImGui::End();
    }

    void OnShutdown() override
    {
        if (input_) input_->Shutdown();
        input_.reset();
        editing_ = false;
        pressed_ = false;
        ui_.reset();
        overlay_.reset();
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

    void SetBackground(const char* name, bool& visible)
    {
        const auto id = UI::UiScreenId::FromString(name);
        const auto result = visible ? ui_->Screens().HideScreen(id) : ui_->Screens().ShowScreen(id);
        if (result.Succeeded()) visible = !visible;
        else LOG_WARN("RmlUiScenario", "%s", result.message.c_str());
    }

    void ProcessInput(const Input::RawInputFrame::DesktopEvent& event)
    {
        using Type = Input::RawInputFrame::DesktopEvent::Type;
        using Key = Input::KeyCode;
        const auto* debug = ImGui::GetCurrentContext() ? &ImGui::GetIO() : nullptr;
        UI::UiInputEvent input;
        switch (event.type)
        {
        case Type::GamepadButton:
        case Type::GamepadConnection:
            return;
        case Type::Key:
        {
            if (debug && debug->WantTextInput) return;
            const auto& key = frame_.keys[event.index];
            if (key.code == Key::F2 || key.code == Key::Escape)
            {
                if (key.pressed && !key.repeat)
                {
                    if (ui_->Screens().MenuStack().empty())
                        (void)ui_->Screens().ShowScreen(UI::UiScreenId::FromString("menu"));
                    else if (key.code == Key::Escape)
                        (void)ui_->NavigateBack();
                }
                return;
            }
            input.type = UI::UiInputEventType::Key;
            input.key = key.code;
            input.pressed = key.pressed;
            input.repeat = key.repeat;
            input.modifiers = key.modifiers;
            break;
        }
        case Type::Text:
            if (debug && debug->WantTextInput) return;
            input.type = UI::UiInputEventType::Text;
            std::memcpy(input.textUtf8, frame_.text[event.index].utf8, sizeof(input.textUtf8));
            break;
        case Type::MouseMove:
            if (debug && debug->WantCaptureMouse) return;
            input.type = UI::UiInputEventType::MouseMove;
            input.x = frame_.mouseMoves[event.index].absX;
            input.y = frame_.mouseMoves[event.index].absY;
            break;
        case Type::MouseButton:
        {
            const auto& button = frame_.mouseButtons[event.index];
            if (button.button != Input::MouseButton::Left) return;
            if (button.pressed && debug && debug->WantCaptureMouse) return;
            if (!button.pressed && !pressed_) return;
            input.type = UI::UiInputEventType::MouseMove;
            input.x = button.x;
            input.y = button.y;
            (void)ui_->SubmitInput(input);
            input.type = UI::UiInputEventType::MouseButton;
            input.mouseButton = button.button;
            input.pressed = button.pressed;
            pressed_ = button.pressed;
            break;
        }
        case Type::MouseScroll:
            if (debug && debug->WantCaptureMouse) return;
            input.type = UI::UiInputEventType::MouseWheel;
            input.wheelX = frame_.mouseScrolls[event.index].deltaX;
            input.wheelY = frame_.mouseScrolls[event.index].deltaY;
            break;
        }
        const auto route = ui_->SubmitInput(input);
        if (!route.gameplayBlocked && input.key == Input::KeyCode::Space &&
            input.pressed && !input.repeat)
        {
            ++gameplayPresses_;
            SetBackground("alternate", alternate_);
        }
    }

    std::unique_ptr<SagaEngine::Platform::IPlatformInputBackend> input_;
    Input::RawInputFrame frame_;
    std::unique_ptr<BorrowedOverlay> overlay_;
    std::unique_ptr<UI::UiRuntimeContext> ui_;
    std::string text_;
    uint32_t width_ = 0, height_ = 0;
    unsigned activations_ = 0;
    unsigned gameplayPresses_ = 0;
    bool contrast_ = false;
    bool alternate_ = false;
    float delta_ = 0;
    bool pressed_ = false;
    bool editing_ = false;
    bool rendered_ = true;
};
SAGA_SANDBOX_REGISTER_SCENARIO(RmlUiScenario);
} // namespace
} // namespace SagaSandbox
