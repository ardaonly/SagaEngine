// SPDX-License-Identifier: MPL-2.0

#pragma once

#include <SagaRuntime/Play/RuntimePlayContracts.hpp>

#include <cstdint>
#include <filesystem>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace SagaEngine::Input { class InputActionSet; class HapticMixer; }
namespace SagaEngine::Render::Backend { class IRenderOverlaySubmission; }

namespace SagaRuntimeApp
{
class RuntimeWorld;
class RuntimeScriptInputPort;
class RuntimeUiSession;
struct RuntimeEvidenceCaptureRequest;
struct RuntimeEvidenceCaptureRecord;

class RuntimeRenderSession final
{
public:
    RuntimeRenderSession(RuntimeWorld& world,
        const std::map<std::string, std::filesystem::path>& artifacts,
        std::vector<SagaRuntime::Play::RuntimeDiagnostic>& diagnostics,
        std::filesystem::path capturePath);
    ~RuntimeRenderSession();

    [[nodiscard]] bool Initialize();
    void Shutdown();
    [[nodiscard]] bool ShouldClose() const noexcept;
    [[nodiscard]] const SagaEngine::Input::InputActionSet& PollLogicalActions(
        RuntimeScriptInputPort& port, std::string_view injectedAction = {}, RuntimeUiSession* ui = nullptr);
    [[nodiscard]] bool ConsumeFocusLost() noexcept;
    [[nodiscard]] SagaEngine::Input::HapticMixer* Haptics() noexcept;
    void ReleaseCursor() noexcept;
    [[nodiscard]] SagaEngine::Render::Backend::IRenderOverlaySubmission*
        OverlaySubmission() noexcept;
    [[nodiscard]] std::uint32_t Width() const noexcept;
    [[nodiscard]] std::uint32_t Height() const noexcept;
    [[nodiscard]] float PixelRatio() const noexcept;
    [[nodiscard]] bool RequestResize(std::uint32_t width, std::uint32_t height);
    [[nodiscard]] bool RenderFrame(RuntimeUiSession* ui,
        const RuntimeEvidenceCaptureRequest* evidence = nullptr);
    [[nodiscard]] bool HasMeaningfulPixels() const noexcept;
    [[nodiscard]] std::size_t LastDrawCount() const noexcept;
    [[nodiscard]] const std::vector<RuntimeEvidenceCaptureRecord>& EvidenceRecords() const noexcept;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
} // namespace SagaRuntimeApp
