// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "RuntimeStateStore.h"
#include "RuntimeHost.h"

#include <SagaEngine/Render/Backend/RenderBackendFactory.h>
#include <SagaEngine/UI/RuntimeUiBootstrapper.h>
#include <SagaRuntime/Play/RuntimePlayContracts.hpp>

#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace SagaRuntimeApp
{

class RuntimeWorld;

struct RuntimeUiBinding
{
    const SagaRuntime::Play::RuntimeUiPromptBinding* prompt = nullptr;
    SagaEngine::Scripting::ScriptEntityHandle entity;
    using Entities = std::map<std::string, SagaEngine::Scripting::ScriptEntityHandle>;
    Entities entities;
};

/// Owns the graphical runtime UI context below the verified UI artifact.
class RuntimeUiSession
{
public:
    [[nodiscard]] static std::optional<RuntimePlayError> ValidateBindings(
        const SagaRuntime::Play::RuntimeUiSetArtifact& ui,
        const RuntimeStateStore::TypedWritePolicy& stateWrites,
        std::vector<std::string>* warnings = nullptr);
    [[nodiscard]] static std::optional<RuntimePlayError> ResolveBinding(
        const SagaRuntime::Play::RuntimeUiSetArtifact& ui,
        const SagaRuntime::Play::RuntimeInputMapArtifact& input,
        const RuntimeWorld& world, const RuntimeStateStore& stateStore,
        RuntimeUiBinding& binding);
    [[nodiscard]] bool Initialize(
        const SagaRuntime::Play::RuntimeUiSetArtifact& ui,
        const SagaRuntime::Play::RuntimeInputMapArtifact& input,
        RuntimeStateStore& state,
        SagaEngine::Scripting::ScriptEntityHandle promptEntity,
        SagaEngine::Render::Backend::IRenderOverlaySubmission& submission,
        std::uint32_t width, std::uint32_t height, float pixelRatio = 1.0F,
        SagaEngine::UI::UiScalePolicy scaling = {},
        RuntimeUiBinding::Entities entities = {});
    /// Consume one window poll before action resolution. The result is borrowed until the next poll.
    [[nodiscard]] const SagaEngine::UI::UiInputFrameResult& RouteInput(
        const SagaEngine::Input::RawInputFrame& raw, const SagaEngine::UI::UiInputFrameOptions& options);
    [[nodiscard]] const std::vector<std::string>& ButtonActions() const noexcept { return buttonActions_; }
    [[nodiscard]] std::optional<SagaEngine::UI::UiElementBounds> ElementBounds(
        const std::string& document, std::string_view element) const;
    /// Reapply labels without reopening documents or changing the gameplay state.
    [[nodiscard]] bool SetLanguage(std::string_view language);
    [[nodiscard]] bool SetAccessibility(SagaEngine::UI::UiAccessibilityPreferences preferences)
    { return context_ && context_->SetAccessibility(preferences); }
    [[nodiscard]] bool SetInputDevice(std::string_view device, std::uint64_t revision = 0);
    [[nodiscard]] bool Render(std::uint32_t width, std::uint32_t height,
                              double deltaSeconds);
    [[nodiscard]] bool PrepareLayout(std::uint32_t width, std::uint32_t height,
                                     float pixelRatio, double deltaSeconds);
    [[nodiscard]] bool SubmitOverlay();
    [[nodiscard]] SagaEngine::UI::UiBindingReport LastBindingReport() const
    { return context_ ? context_->LastBindingReport() : SagaEngine::UI::UiBindingReport{}; }
    [[nodiscard]] std::optional<SagaEngine::UI::UiElementBounds>
        PromptBounds() const;
    [[nodiscard]] float PixelRatio() const noexcept { return pixelRatio_; }
    void Shutdown() noexcept;
    [[nodiscard]] const std::string& PromptText() const noexcept { return promptText_; }
    [[nodiscard]] std::size_t LastDrawCallCount() const noexcept
    { return context_ ? context_->LastRenderStats().drawCallCount : 0U; }
    [[nodiscard]] const std::vector<std::string>& VisibleDocuments() const noexcept
    { return visibleDocuments_; }

private:
    std::unique_ptr<SagaEngine::UI::UiRuntimeContext> context_;
    const SagaRuntime::Play::RuntimeUiSetArtifact* ui_ = nullptr;
    const SagaRuntime::Play::RuntimeUiPromptBinding* prompt_ = nullptr;
    const SagaRuntime::Play::RuntimeInputMapArtifact* input_ = nullptr;
    RuntimeStateStore* state_ = nullptr;
    RuntimeUiBinding::Entities entities_;
    SagaEngine::Scripting::ScriptEntityHandle promptEntity_;
    std::string language_;
    std::string inputDevice_;
    std::uint64_t bindingRevision_ = 0;
    std::string promptText_;
    std::vector<std::string> visibleDocuments_;
    std::vector<std::string> buttonActions_;
    SagaEngine::UI::UiScalePolicy scaling_;
    float pixelRatio_ = 1.0F;
    bool layoutPrepared_ = false;
};

} // namespace SagaRuntimeApp
