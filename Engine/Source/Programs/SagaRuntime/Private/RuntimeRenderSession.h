// SPDX-License-Identifier: MPL-2.0

#pragma once

#include "RuntimeGraphicsSettings.h"

#include <SagaRuntime/Play/RuntimePlayContracts.hpp>

#include <array>
#include <cstdint>
#include <optional>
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
class RuntimeAudioSession;
class RuntimeScriptInputPort;
class RuntimeUiSession;
class RuntimeCameraRig;
class RuntimeGraphics;
struct RuntimeEvidenceCaptureRequest;
struct RuntimeEvidenceCaptureRecord;

class RuntimeRenderSession final
{
public:
    RuntimeRenderSession(RuntimeWorld& world,
        const std::map<std::string, std::filesystem::path>& artifacts,
        std::vector<SagaRuntime::Play::RuntimeDiagnostic>& diagnostics,
        std::filesystem::path capturePath,
        std::shared_ptr<const SagaRuntime::Play::ContentPack> pack = {});
    ~RuntimeRenderSession();

    /// Before Initialize: use and keep the player's graphics settings in
    /// `settingsFile` (none: nothing is saved), changed by `options`. Without
    /// this call the window and the renderer keep their defaults.
    void UseGraphicsSettings(std::filesystem::path settingsFile, const RuntimeGraphicsOptions& options);
    /// Before Initialize: the project's screen, for the window's size and
    /// shape, whether it starts filling the screen and how the picture fits.
    /// Without this call the window opens as Saga games always did.
    void UseScreen(const SagaRuntime::Play::GameScreenSettings& screen);
    [[nodiscard]] bool Initialize();
    /// The settings in use since Initialize, when UseGraphicsSettings was called.
    [[nodiscard]] const std::optional<RuntimeGraphicsChoice>& Graphics() const noexcept;
    /// Draws another world in the same window. Meshes and materials both
    /// scenes use are kept; the new ones are uploaded. Null between worlds,
    /// when nothing may be drawn.
    [[nodiscard]] bool SetWorld(RuntimeWorld* world);
    void Shutdown();
    [[nodiscard]] bool ShouldClose() const noexcept;
    [[nodiscard]] const SagaEngine::Input::InputActionSet& PollLogicalActions(
        RuntimeScriptInputPort& port, std::string_view injectedAction = {}, RuntimeUiSession* ui = nullptr);
    [[nodiscard]] bool ConsumeFocusLost() noexcept;
    /// True if a blocking permission dialog was shown this frame.
    bool PollPlayerDevices(RuntimeAudioSession* audio);
    void CloseWebcam();
    [[nodiscard]] SagaEngine::Input::HapticMixer* Haptics() noexcept;
    void ReleaseCursor() noexcept;
    /// A ray from the camera through where the player clicked in the last
    /// poll, or through the middle of the view while the cursor is locked.
    struct ClickRay
    {
        std::array<float, 3> origin{};
        std::array<float, 3> direction{}; ///< Unit length.
        float length = 0.0f;              ///< To the camera's far plane.
    };
    /// The last poll's click, once: the next call returns none until another.
    [[nodiscard]] std::optional<ClickRay> TakeClick() noexcept;
    [[nodiscard]] SagaEngine::Render::Backend::IRenderOverlaySubmission*
        OverlaySubmission() noexcept;
    [[nodiscard]] std::uint32_t Width() const noexcept;
    [[nodiscard]] std::uint32_t Height() const noexcept;
    [[nodiscard]] float PixelRatio() const noexcept;
    /// The width of the game's picture, without black bars, over its height.
    [[nodiscard]] float GameAspect() const noexcept;
    [[nodiscard]] bool RequestResize(std::uint32_t width, std::uint32_t height);
    /// Leaving a scene: the screen is `progress` of the way to the fade's
    /// color, from 0 to 1. The color stays on it until ArriveInScene.
    void LeaveScene(const SagaRuntime::Play::RuntimeSceneFade& fade, float progress) noexcept;
    /// Arriving in a scene, after SetWorld: the color clears off the screen
    /// over the scene's fade-in, or the last scene's when this one has no
    /// fade. A scene with a fade arrives from its color even when the last
    /// one left at once.
    void ArriveInScene(const SagaRuntime::Play::RuntimeSceneFade* fade) noexcept;
    /// What scripts ask of the camera, borrowed; null draws the scene's own.
    void UseCameraRig(const RuntimeCameraRig* rig) noexcept;
    /// What scripts ask of the look and the player's settings, borrowed; null
    /// draws the scene's own.
    void UseGraphics(RuntimeGraphics* graphics) noexcept;
    [[nodiscard]] bool RenderFrame(RuntimeUiSession* ui,
        const RuntimeEvidenceCaptureRequest* evidence = nullptr, double gameSpeed = 1.0);
    [[nodiscard]] bool HasMeaningfulPixels() const noexcept;
    [[nodiscard]] std::size_t LastDrawCount() const noexcept;
    [[nodiscard]] const std::vector<RuntimeEvidenceCaptureRecord>& EvidenceRecords() const noexcept;

private:
    struct Impl;
    bool InitializeTarget(RuntimeRenderSession* owner);
    void PollViews();
    bool DrawView(RuntimeUiSession* ui, const RuntimeEvidenceCaptureRequest* evidence,
                  double gameSpeed, Impl* shared);
    std::unique_ptr<Impl> impl_;
};
} // namespace SagaRuntimeApp
