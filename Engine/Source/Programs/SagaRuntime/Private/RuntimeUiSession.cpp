// SPDX-License-Identifier: MPL-2.0
#include "RuntimeUiSession.h"

#include "RuntimeScriptSession.h"
#include "RuntimeUiPromptController.h"

#include <SagaEngine/UI/UiBackendFactory.h>

#include <algorithm>
#include <cmath>
#include <type_traits>
#include <utility>

namespace SagaRuntimeApp
{
namespace UI = SagaEngine::UI;
namespace
{
UI::UiScreenId ScreenId(const SagaRuntime::Play::RuntimeUiSetArtifact& ui,
                        const std::string& documentId)
{
    return UI::UiScreenId::FromString(ui.screenId + "." + documentId);
}

std::string ValueText(const RuntimeStateValue& value)
{
    return std::visit([](const auto& item) -> std::string
    {
        using T = std::decay_t<decltype(item)>;
        if constexpr (std::is_same_v<T, bool>) return item ? "true" : "false";
        else if constexpr (std::is_same_v<T, std::string>) return item;
        else if constexpr (std::is_same_v<T, double>)
        {
            auto text = std::to_string(item);
            while (text.size() > 1 && text.back() == '0') text.pop_back();
            if (!text.empty() && text.back() == '.') text.pop_back();
            return text;
        }
        else return std::to_string(item);
    }, value);
}

std::string Format(std::string pattern, std::string_view token,
                   std::string_view value)
{
    const auto position = pattern.find(token);
    if (position != std::string::npos)
        pattern.replace(position, token.size(), value);
    return pattern;
}
}

bool RuntimeUiSession::Initialize(
    const SagaRuntime::Play::RuntimeUiSetArtifact& ui,
    const SagaRuntime::Play::RuntimeInputMapArtifact& input,
    RuntimeStateStore& state,
    const SagaEngine::Scripting::ScriptEntityHandle promptEntity,
    SagaEngine::Render::Backend::IRenderOverlaySubmission& submission,
    const std::uint32_t width, const std::uint32_t height,
    const float pixelRatio, const UI::UiScalePolicy scaling)
{
    Shutdown();
    if (!width || !height || !std::isfinite(pixelRatio) || pixelRatio <= 0) return false;
    pixelRatio_ = pixelRatio;
    scaling_ = scaling;
    if (ui.documents.empty() || ui.stylesheets.empty() ||
        ui.fonts.empty() || !promptEntity.IsValid() ||
        (ui.schemaVersion == 1 && (ui.documents.size() != 1 ||
                                   ui.prompts.size() != 1)))
        return false;
    UI::UiRuntimeBootstrapRequest request;
    request.backend = UI::Backends::CreateRmlUiUiBackend();
    request.viewport = {width, height, pixelRatio_, scaling_};
    request.overlaySubmission = &submission;
    for (const auto& document : ui.documents)
    {
        if (!request.verifiedDocuments.emplace(document.documentId, document.path).second)
            return false;
        request.verifiedResourcePaths.push_back(document.path);
        // Single prompts start visible. Multi-screen visibility comes from
        // the first state snapshot, before any overlay is submitted.
        UI::UiScreenDescriptor screen{ScreenId(ui, document.documentId),
            UI::UiDocumentId::FromContent(document.documentId),
            UI::UiScreenLoadPolicy::Preload, ui.schemaVersion == 1};
        if (ui.schemaVersion == 1) screen.overlay = UI::UiOverlayPolicy::GameplayOnly;
        request.screens.push_back(std::move(screen));
    }
    for (const auto& stylesheet : ui.stylesheets)
        request.verifiedResourcePaths.push_back(stylesheet.path);
    for (const auto& font : ui.fonts)
    {
        request.fontPaths.push_back(font.path);
        request.verifiedResourcePaths.push_back(font.path);
    }
    auto result = UI::BootstrapRuntimeUi(std::move(request));
    if (!result.context) return false;
    context_ = std::move(result.context);
    prompt_ = ui.prompts.empty() ? nullptr : &ui.prompts.front();
    ui_ = &ui;
    input_ = &input;
    state_ = &state;
    promptEntity_ = promptEntity;
    if (prompt_)
    {
        const auto text = RuntimeUiPromptController::Compose(
            *prompt_, *input_, *state_, promptEntity_);
        if (!text || !context_->SetElementText(
                ScreenId(ui, ui.documents.front().documentId), prompt_->elementId, *text))
        { Shutdown(); return false; }
        promptText_ = *text;
    }
    inputDevice_.clear();
    if (!SetInputDevice("Keyboard")) { Shutdown(); return false; }
    return true;
}

const UI::UiInputFrameResult& RuntimeUiSession::RouteInput(
    const SagaEngine::Input::RawInputFrame& raw, const UI::UiInputFrameOptions& options)
{
    static const UI::UiInputFrameResult empty;
    return context_ ? context_->RouteInputFrame(raw, options) : empty;
}

bool RuntimeUiSession::SetInputDevice(std::string_view device, std::uint64_t revision)
{
    if (!context_ || !ui_ || !input_) return false;
    if (device == inputDevice_ && revision == bindingRevision_) return true;
    for (const auto& binding : ui_->inputLabelBindings)
    {
        const auto& actions = input_->actions;
        const auto action = std::find_if(actions.begin(), actions.end(),
            [&](const auto& item) { return item.actionId == binding.actionId; });
        if (action == actions.end()) return false;
        const auto label = RuntimeUiPromptController::Label(*action, device);
        if (label.empty() || !context_->SetElementText(
                ScreenId(*ui_, binding.documentId), binding.elementId,
                Format(binding.format, "{label}", std::string(label)))) return false;
    }
    bindingRevision_ = revision;
    inputDevice_ = device;
    return true;
}

bool RuntimeUiSession::Render(const std::uint32_t width, const std::uint32_t height,
                              const double deltaSeconds)
{
    if (!PrepareLayout(width, height, pixelRatio_, deltaSeconds)) return false;
    return !width || !height || SubmitOverlay();
}

bool RuntimeUiSession::PrepareLayout(
    const std::uint32_t width, const std::uint32_t height,
    const float pixelRatio, const double deltaSeconds)
{
    layoutPrepared_ = false;
    if (!context_ || !std::isfinite(pixelRatio) || pixelRatio <= 0.0F) return false;
    if (!width || !height) return true;
    pixelRatio_ = pixelRatio;
    context_->SetViewport({width, height, pixelRatio_, scaling_});
    if (prompt_)
    {
        const auto text = RuntimeUiPromptController::Compose(
            *prompt_, *input_, *state_, promptEntity_, inputDevice_);
        if (!text || (*text != promptText_ && !context_->SetElementText(
                ScreenId(*ui_, ui_->documents.front().documentId), prompt_->elementId, *text))) return false;
        promptText_ = *text;
    }
    if (ui_ && ui_->schemaVersion == 2)
    {
        visibleDocuments_.clear();
        for (const auto& binding : ui_->textBindings)
        {
            const auto snapshot = state_->SnapshotValue(
                promptEntity_, binding.behaviorId, binding.stateKey);
            if (!snapshot ||
                !context_->SetElementText(ScreenId(*ui_, binding.documentId),
                    binding.elementId, Format(binding.format, "{value}",
                                              ValueText(snapshot->value))))
                return false;
        }
        for (const auto& resource : ui_->documents)
        {
            const auto screen = ScreenId(*ui_, resource.documentId);
            const auto snapshot = state_->SnapshotValue(
                promptEntity_, resource.visibilityBehaviorId,
                resource.visibilityStateKey);
            if (!snapshot ||
                !std::holds_alternative<std::string>(snapshot->value))
                return false;
            const auto& value = std::get<std::string>(snapshot->value);
            const bool visible = std::find(resource.visibilityEqualsAny.begin(),
                resource.visibilityEqualsAny.end(), value) !=
                resource.visibilityEqualsAny.end();
            const auto change = visible ? context_->Screens().ShowScreen(screen)
                                        : context_->Screens().HideScreen(screen);
            if (!change.Succeeded()) return false;
            if (visible) visibleDocuments_.push_back(resource.documentId);
        }
    }
    context_->Update(deltaSeconds);
    // Visibility changes can emit focus events even on a read-only HUD.
    (void)context_->DispatchUiEvents();
    layoutPrepared_ = ui_ && ui_->schemaVersion == 2
        ? true : PromptBounds().has_value();
    return layoutPrepared_;
}

bool RuntimeUiSession::SubmitOverlay()
{
    if (!layoutPrepared_) return false;
    layoutPrepared_ = false;
    return context_->Render();
}

std::optional<UI::UiElementBounds> RuntimeUiSession::PromptBounds() const
{
    if (!context_ || !ui_) return std::nullopt;
    if (prompt_)
        return context_->ElementBounds(
            ScreenId(*ui_, ui_->documents.front().documentId), prompt_->elementId);
    if (!ui_->textBindings.empty())
    {
        const auto& binding = ui_->textBindings.front();
        return context_->ElementBounds(ScreenId(*ui_, binding.documentId), binding.elementId);
    }
    return std::nullopt;
}

void RuntimeUiSession::Shutdown() noexcept
{
    context_.reset();
    ui_ = nullptr;
    prompt_ = nullptr;
    input_ = nullptr;
    state_ = nullptr;
    promptEntity_ = {};
    promptText_.clear();
    visibleDocuments_.clear();
    pixelRatio_ = 1.0F;
    layoutPrepared_ = false;
}

std::optional<RuntimePlayError> RuntimeUiSession::ValidateBindings(
    const SagaRuntime::Play::RuntimeUiSetArtifact& ui,
    const RuntimeStateStore::TypedWritePolicy& stateWrites)
{
    if (ui.schemaVersion == 1 && ui.prompts.size() != 1)
        return RuntimePlayError{"Runtime.UI.PromptBindingInvalid",
            "Exactly one verified runtime prompt is required.",
            "UiBootstrapFailure"};
    if (ui.schemaVersion == 1)
    {
        const auto& prompt = ui.prompts.front();
        const auto allowed = stateWrites.find(prompt.behaviorId);
        if (allowed == stateWrites.end() ||
            !allowed->second.contains(prompt.stateKey) ||
            allowed->second.at(prompt.stateKey) != "Bool")
            return RuntimePlayError{"Runtime.UI.StateContractMismatch",
                "Verified UI prompt state is absent from the behavior state-access contract.",
                "UiBootstrapFailure"};
    }
    else
    {
        for (const auto& binding : ui.textBindings)
        {
            const auto allowed = stateWrites.find(binding.behaviorId);
            if (allowed == stateWrites.end() ||
                !allowed->second.contains(binding.stateKey) ||
                allowed->second.at(binding.stateKey) != binding.valueType)
                return RuntimePlayError{"Runtime.UI.StateContractMismatch",
                    "Typed UI text state is absent from the behavior contract.",
                    "UiBootstrapFailure"};
        }
        for (const auto& document : ui.documents)
        {
            const auto allowed =
                stateWrites.find(document.visibilityBehaviorId);
            if (allowed == stateWrites.end() ||
                !allowed->second.contains(document.visibilityStateKey) ||
                allowed->second.at(document.visibilityStateKey) !=
                    document.visibilityValueType)
                return RuntimePlayError{"Runtime.UI.StateContractMismatch",
                    "Typed UI visibility state is absent from the behavior contract.",
                    "UiBootstrapFailure"};
        }
    }
    return std::nullopt;
}

std::optional<RuntimePlayError> RuntimeUiSession::ResolveBinding(
    const SagaRuntime::Play::RuntimeUiSetArtifact& ui,
    const SagaRuntime::Play::RuntimeInputMapArtifact& input,
    const RuntimeWorld& world, const RuntimeStateStore& stateStore,
    RuntimeUiBinding& binding)
{
    binding = {};
    if (ui.schemaVersion == 1)
    {
        if (ui.prompts.size() != 1)
            return RuntimePlayError{"Runtime.UI.PromptBindingInvalid",
                "Exactly one verified runtime prompt is required.",
                "UiBootstrapFailure"};
        binding.prompt = &ui.prompts.front();
        binding.entity = world.Handle(binding.prompt->entityId);
        const auto text = RuntimeUiPromptController::Compose(
            *binding.prompt, input, stateStore, binding.entity);
        if (!text)
            return RuntimePlayError{"Runtime.UI.PromptStateUnavailable",
                "The prompt could not join verified input and active script state.",
                "UiBootstrapFailure"};
    }
    else
    {
        if (ui.textBindings.empty() && ui.documents.empty())
            return RuntimePlayError{"Runtime.UI.EntityMissing",
                "Typed UI binding entity is absent from the runtime scene.", "UiBootstrapFailure"};
        const auto entityId = !ui.textBindings.empty()
            ? ui.textBindings.front().entityId
            : ui.documents.front().visibilityEntityId;
        binding.entity = world.Handle(entityId);
        if (!binding.entity.IsValid())
            return RuntimePlayError{"Runtime.UI.EntityMissing",
                "Typed UI binding entity is absent from the runtime scene.",
                "UiBootstrapFailure"};
    }
    return std::nullopt;
}

} // namespace SagaRuntimeApp
