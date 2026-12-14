// SPDX-License-Identifier: MPL-2.0
#include "RuntimeUiSession.h"

#include "RuntimeScriptSession.h"
#include "RuntimeUiPromptController.h"

#include <SagaEngine/UI/UiBackendFactory.h>

#include <algorithm>
#include <cmath>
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

bool ConfigureBindings(UI::UiRuntimeContext& context,
                       const SagaRuntime::Play::RuntimeUiSetArtifact& ui,
                       RuntimeStateStore& state, SagaEngine::Scripting::ScriptEntityHandle entity)
{
    UI::UiBindingSet set;
    set.read = [&state, entity](const UI::UiDataKey& key) -> std::optional<UI::UiDataValue>
    {
        auto snapshot = state.SnapshotValue(entity, key.scope, key.name);
        if (!snapshot) return std::nullopt;
        return std::move(snapshot->value);
    };
    for (const auto& binding : ui.textBindings)
    {
        UI::UiDataType type;
        if (binding.valueType == "Bool") type = UI::UiDataType::Bool;
        else if (binding.valueType == "Int32") type = UI::UiDataType::Int32;
        else if (binding.valueType == "Double") type = UI::UiDataType::Double;
        else if (binding.valueType == "String") type = UI::UiDataType::String;
        else return false;
        set.text.push_back({ScreenId(ui, binding.documentId), binding.elementId,
            {binding.behaviorId, binding.stateKey}, binding.format, type});
    }
    for (const auto& binding : ui.progressBindings)
        set.progress.push_back({ScreenId(ui, binding.documentId), binding.elementId,
            {binding.behaviorId, binding.stateKey}});
    for (const auto& document : ui.documents)
    {
        if (document.visibilityEqualsAny.empty()) return false;
        set.visibility.push_back({ScreenId(ui, document.documentId),
            {document.visibilityBehaviorId, document.visibilityStateKey}, document.visibilityEqualsAny});
    }
    return context.SetBindings(std::move(set));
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
    for (const auto& image : ui.images)
        request.verifiedResourcePaths.push_back(image.path);
    for (const auto& font : ui.fonts)
    {
        request.fontPaths.push_back(font.path);
        request.verifiedResourcePaths.push_back(font.path);
    }
    auto result = UI::BootstrapRuntimeUi(std::move(request));
    if (!result.context) return false;
    context_ = std::move(result.context);
    if (ui.schemaVersion == 2 && !ConfigureBindings(*context_, ui, state, promptEntity))
    {
        Shutdown();
        return false;
    }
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
    visibleDocuments_.clear();
    if (!context_->Update(deltaSeconds)) return false;
    if (ui_ && ui_->schemaVersion == 2)
    {
        for (const auto& resource : ui_->documents)
            if (context_->Screens().WantsVisible(ScreenId(*ui_, resource.documentId)))
                visibleDocuments_.push_back(resource.documentId);
    }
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
        for (const auto& binding : ui.progressBindings)
        {
            const auto allowed = stateWrites.find(binding.behaviorId);
            if (allowed == stateWrites.end() ||
                !allowed->second.contains(binding.stateKey) ||
                allowed->second.at(binding.stateKey) != "Double")
                return RuntimePlayError{"Runtime.UI.StateContractMismatch",
                    "UI progress requires a Double state write.", "UiBootstrapFailure"};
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
