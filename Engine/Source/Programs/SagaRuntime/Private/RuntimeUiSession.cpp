// SPDX-License-Identifier: MPL-2.0
#include "RuntimeUiSession.h"

#include "RuntimeScriptSession.h"
#include "RuntimeUiPromptController.h"

#include <SagaEngine/UI/UiBackendFactory.h>
#include <SagaEngine/UI/UiTextCatalog.h>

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

template<class Binding>
std::string LocalizedFormat(const SagaRuntime::Play::RuntimeUiSetArtifact& ui,
                            const Binding& binding, std::string_view language)
{
    if (ui.localizedText.empty()) return binding.format;
    const UI::UiTextCatalogView catalog{ui.localizedText, ui.defaultLanguage};
    const auto label = catalog.Resolve(binding.documentId + "/" + binding.elementId, language);
    return label.status == UI::UiTextStatus::Missing ? binding.format : std::string(label.text);
}

bool ConfigureBindings(UI::UiRuntimeContext& context,
                       const SagaRuntime::Play::RuntimeUiSetArtifact& ui,
                       RuntimeStateStore& state, SagaEngine::Scripting::ScriptEntityHandle entity,
                       const RuntimeUiBinding::Entities& entities, std::string_view language)
{
    UI::UiBindingSet set;
    set.read = [&state, entity, entities](const UI::UiDataKey& key) -> std::optional<UI::UiDataValue>
    {
        // Single-owner previews can supply just the initial entity. Resolved
        // scene bindings must never fall back to a different instance.
        const auto owner = entities.find(key.instance);
        if (owner == entities.end() && !entities.empty()) return std::nullopt;
        auto snapshot = state.SnapshotValue(owner == entities.end() ? entity : owner->second,
                                            key.scope, key.name);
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
            {binding.behaviorId, binding.stateKey, binding.entityId}, LocalizedFormat(ui, binding, language), type});
    }
    for (const auto& binding : ui.progressBindings)
        set.progress.push_back({ScreenId(ui, binding.documentId), binding.elementId,
            {binding.behaviorId, binding.stateKey, binding.entityId}});
    for (const auto& document : ui.documents)
    {
        if (document.visibilityEqualsAny.empty()) return false;
        set.visibility.push_back({ScreenId(ui, document.documentId),
            {document.visibilityBehaviorId, document.visibilityStateKey, document.visibilityEntityId},
            document.visibilityEqualsAny});
    }
    return context.SetBindings(std::move(set));
}
} // namespace

bool RuntimeUiSession::Initialize(
    const SagaRuntime::Play::RuntimeUiSetArtifact& ui,
    const SagaRuntime::Play::RuntimeInputMapArtifact& input,
    RuntimeStateStore& state,
    const SagaEngine::Scripting::ScriptEntityHandle promptEntity,
    SagaEngine::Render::Backend::IRenderOverlaySubmission& submission,
    const std::uint32_t width, const std::uint32_t height,
    const float pixelRatio, const UI::UiScalePolicy scaling,
    RuntimeUiBinding::Entities entities)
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
    for (const auto& resource : ui.templates)
        request.verifiedResourcePaths.push_back(resource.path);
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
    prompt_ = ui.prompts.empty() ? nullptr : &ui.prompts.front();
    ui_ = &ui;
    input_ = &input;
    state_ = &state;
    promptEntity_ = promptEntity;
    entities_ = std::move(entities);
    if (prompt_)
    {
        const auto text = RuntimeUiPromptController::Compose(
            *prompt_, *input_, *state_, promptEntity_);
        if (!text || !context_->SetElementText(
                ScreenId(ui, ui.documents.front().documentId), prompt_->elementId, *text))
        { Shutdown(); return false; }
        promptText_ = *text;
    }
    for (const auto& label : ui.inputLabelBindings)
    {
        if (!label.activateOnClick) continue;
        UI::UiActionBinding button;
        button.screenId = ScreenId(ui, label.documentId);
        button.elementId = UI::UiElementId::FromString(label.elementId);
        button.eventType = UI::UiEventType::Click;
        button.actionType = UI::UiActionType::EmitNamedAction;
        button.actionId = UI::UiActionId::FromString(label.actionId);
        if (!context_->RegisterActionBinding(button).Succeeded()) { Shutdown(); return false; }
    }
    if (!SetLanguage(ui.defaultLanguage)) { Shutdown(); return false; }
    return true;
}

const UI::UiInputFrameResult& RuntimeUiSession::RouteInput(
    const SagaEngine::Input::RawInputFrame& raw, const UI::UiInputFrameOptions& options)
{
    static const UI::UiInputFrameResult empty;
    buttonActions_.clear();
    if (!context_) return empty;
    const auto& routed = context_->RouteInputFrame(raw, options);
    for (auto& command : context_->DrainNamedActions())
        if (options.focused && !options.hostMouse)
            buttonActions_.push_back(std::move(command.actionId.value));
    return routed;
}

bool RuntimeUiSession::SetLanguage(std::string_view language)
{
    if (!context_ || !ui_ || !state_) return false;
    if (language.empty()) language = ui_->defaultLanguage;
    if (!inputDevice_.empty() && (ui_->localizedText.empty() || language_ == language)) return true;
    if (ui_->schemaVersion == 2)
    {
        const UI::UiTextCatalogView catalog{ui_->localizedText, ui_->defaultLanguage};
        for (const auto& entry : ui_->localizedText)
        {
            const auto& key = entry.first;
            const auto slash = key.find('/');
            if (slash == key.npos) return false;
            const auto document = key.substr(0, slash);
            const auto element = key.substr(slash + 1);
            const auto matches = [&](const auto& item) {
                return item.documentId == document && item.elementId == element;
            };
            // Dynamic targets have a single writer, even when the language changes.
            if (std::any_of(ui_->textBindings.begin(), ui_->textBindings.end(), matches) ||
                std::any_of(ui_->inputLabelBindings.begin(), ui_->inputLabelBindings.end(), matches))
                continue;
            const auto result = catalog.Resolve(key, language);
            if (result.status == UI::UiTextStatus::Missing ||
                !context_->SetElementText(ScreenId(*ui_, document), element, result.text)) return false;
        }
        if (!ConfigureBindings(*context_, *ui_, *state_, promptEntity_, entities_, language)) return false;
    }
    language_ = language;
    const auto device = inputDevice_.empty() ? std::string("Keyboard") : inputDevice_;
    inputDevice_.clear();
    return SetInputDevice(device, bindingRevision_);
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
        if (action == actions.end() || (binding.activateOnClick && action->valueType != "Button"))
            return false;
        const auto label = RuntimeUiPromptController::Label(*action, device);
        if (label.empty() || !context_->SetElementText(
                ScreenId(*ui_, binding.documentId), binding.elementId,
                UI::FormatUiText(LocalizedFormat(*ui_, binding, language_), std::string(label), "label"))) return false;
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
    // Only a visible button screen owns the pointer. Physical shortcuts stay
    // with the input map, including device profiles and exclusive contexts.
    UI::UiInputCaptureState capture;
    for (const auto& label : ui_->inputLabelBindings)
    {
        if (!label.activateOnClick ||
            std::find(visibleDocuments_.begin(), visibleDocuments_.end(), label.documentId) ==
                visibleDocuments_.end()) continue;
        capture.mouseCaptured = true;
        capture.focusedSurface.screenId = ScreenId(*ui_, label.documentId);
        break;
    }
    context_->InputRouter().SetCaptureState(std::move(capture));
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

std::optional<UI::UiElementBounds> RuntimeUiSession::ElementBounds(
    const std::string& document, std::string_view element) const
{
    if (!context_ || !ui_) return std::nullopt;
    return context_->ElementBounds(ScreenId(*ui_, document), element);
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
    entities_.clear();
    language_.clear();
    inputDevice_.clear();
    bindingRevision_ = 0;
    promptText_.clear();
    visibleDocuments_.clear();
    buttonActions_.clear();
    pixelRatio_ = 1.0F;
    layoutPrepared_ = false;
}

std::optional<RuntimePlayError> RuntimeUiSession::ValidateBindings(
    const SagaRuntime::Play::RuntimeUiSetArtifact& ui,
    const RuntimeStateStore::TypedWritePolicy& stateWrites,
    std::vector<std::string>* warnings)
{
    // A text, bar or screen that no behavior writes stays empty or hidden; a
    // renamed key or a removed script is an everyday edit, so the game plays on.
    const auto warn = [warnings](std::string line)
    {
        if (warnings && std::find(warnings->begin(), warnings->end(), line) == warnings->end())
            warnings->push_back(std::move(line));
    };
    const auto writes = [&stateWrites](const std::string& behavior, const std::string& key,
                                       const std::string& type)
    {
        const auto allowed = stateWrites.find(behavior);
        return allowed != stateWrites.end() && allowed->second.contains(key) &&
               allowed->second.at(key) == type;
    };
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
            if (!writes(binding.behaviorId, binding.stateKey, binding.valueType))
                warn("The interface shows \"" + binding.stateKey + "\" in \"" + binding.elementId +
                     "\", but no behavior writes it as " + binding.valueType + ". That text stays empty.");
        for (const auto& binding : ui.progressBindings)
            if (!writes(binding.behaviorId, binding.stateKey, "Double"))
                warn("The interface fills \"" + binding.elementId + "\" from \"" + binding.stateKey +
                     "\", but no behavior writes it as a number. That bar stays empty.");
        for (const auto& document : ui.documents)
            if (!writes(document.visibilityBehaviorId, document.visibilityStateKey,
                        document.visibilityValueType))
                warn("The screen \"" + document.documentId + "\" shows when \"" +
                     document.visibilityStateKey + "\" has a value, but no behavior writes it as " +
                     document.visibilityValueType + ". That screen stays hidden.");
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
        const auto resolve = [&](const std::string& id)
        {
            if (!binding.entities.contains(id)) binding.entities.emplace(id, world.Handle(id));
        };
        for (const auto& text : ui.textBindings) resolve(text.entityId);
        for (const auto& bar : ui.progressBindings) resolve(bar.entityId);
        for (const auto& doc : ui.documents) resolve(doc.visibilityEntityId);
        for (const auto& [id, handle] : binding.entities)
            if (!handle.IsValid())
                return RuntimePlayError{"Runtime.UI.EntityMissing",
                    "UI binding entity is absent from the runtime scene: " + id, "UiBootstrapFailure"};
        binding.entity = binding.entities.at(entityId);
    }
    return std::nullopt;
}

} // namespace SagaRuntimeApp
