// SPDX-License-Identifier: MPL-2.0
#include "RuntimeUiPromptController.h"

namespace SagaRuntimeApp
{

std::string_view RuntimeUiPromptController::Label(
    const SagaRuntime::Play::RuntimeInputAction& action, std::string_view device)
{
    const SagaRuntime::Play::RuntimePhysicalBinding* fallback = nullptr;
    for (const auto& binding : action.bindings)
    {
        if (binding.device == device) return binding.displayLabel;
        if (!fallback || (fallback->device != "Keyboard" && binding.device == "Keyboard"))
            fallback = &binding;
    }
    return fallback ? std::string_view(fallback->displayLabel) : std::string_view{};
}

std::optional<std::string> RuntimeUiPromptController::Compose(
    const SagaRuntime::Play::RuntimeUiPromptBinding& prompt,
    const SagaRuntime::Play::RuntimeInputMapArtifact& input,
    const RuntimeStateStore& state,
    const SagaEngine::Scripting::ScriptEntityHandle entity, const std::string_view device)
{
    const SagaRuntime::Play::RuntimeInputAction* matched = nullptr;
    for (const auto& action : input.actions)
        if (action.actionId == prompt.actionId)
        {
            if (matched != nullptr) return std::nullopt;
            matched = &action;
        }
    if (!matched) return std::nullopt;
    const auto label = Label(*matched, device);
    if (label.empty()) return std::nullopt;
    const auto snapshot = state.Snapshot(entity, prompt.behaviorId, prompt.stateKey);
    if (!snapshot) return std::nullopt;
    return "[" + std::string(label) + "] " +
        (snapshot->value ? prompt.trueLabel : prompt.falseLabel);
}

} // namespace SagaRuntimeApp
