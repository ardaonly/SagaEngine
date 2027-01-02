// SPDX-License-Identifier: MPL-2.0
/// @file DiligentRenderBackend.h
/// @brief Diligent implementation of the IRenderBackend seam.
///
/// Layer  : SagaEngine / Render / Backend / Diligent
/// Purpose: Concrete GPU backend with real mesh/material pipeline.
///
///   Current capabilities:
///     * Initialize    — device + context + swapchain + CameraCB + solid shaders.
///     * CreateMesh    — upload VB + IB from MeshAsset LOD 0, cache by MeshId.
///     * CreateMaterial— lookup/create PSO (keyed by cull/queue/depth), create SRB.
///     * BeginFrame    — bind swap-chain RTV/DSV and clear.
///     * Submit        — update CameraCB (g_ViewProj + g_Model per DrawItem),
///                       bind PSO/VB/IB, draw indexed or non-indexed.
///     * EndFrame      — Present() via the swap chain.
///     * Shutdown      — release all GPU resources.
///     * OnResize      — ISwapChain::Resize().
///
/// Design rules:
///   - The public header does NOT leak Diligent headers into its includers.
///     All Diligent types live inside the pimpl Impl struct defined in the
///     corresponding .cpp. IRenderBackend.h's contract ("no Diligent in
///     the public seam") stays intact all the way out to call sites.
///   - Init/device errors log and return false. Per-frame draw-time errors
///     log and skip the draw — the frame lifecycle never skips EndFrame.
///   - One renderer per view. Views on the same device render in sequence.
///   - Factory init is runtime-owned; shader source is kept private here.
///
/// Not this class's problem:
///   - Descriptor heaps, resource streaming, command-list multi-threading
///   - Window / input — window ownership lives in program composition, not Render.

#pragma once

#include "SagaEngine/Render/Backend/Diligent/DiligentDeviceServices.h"
#include "SagaEngine/Render/Backend/RenderBackendFactory.h"

#include <cstdint>
#include <memory>
#include <string_view>
#include <vector>

namespace SagaEngine::Graphics::Backends::Diligent::Runtime
{
class DiligentGraphicsRuntime;
}

namespace SagaEngine::Render::Backend
{

struct RenderFrameDiagnostics
{
    std::uint32_t submittedDrawItems    = 0;
    std::uint32_t rejectedDrawItems     = 0;
    /// Draws left out of the camera's passes because their bounds lie
    /// outside its view; the shadow passes still draw them.
    std::uint32_t viewCulledDrawItems = 0;
    /// Opaque pass draws at each level of detail, finest first.
    std::uint32_t mainPassDrawsByLod[4] = {};
    /// Draw calls, in every pass, that drew two or more draws of one mesh
    /// at once, and the draws they drew. A pass counts each such call once
    /// in its own draw calls.
    std::uint32_t instancedDrawCalls = 0;
    std::uint32_t instancedDrawItems = 0;
    /// Particle emitters drawn this frame and their draw calls, the slots
    /// they drew, emitters left out for a missing id, rate or lifetime or
    /// past the quality's budget, and the update passes that ran.
    std::uint32_t particleEmittersDrawn = 0;
    std::uint32_t particleDrawCalls = 0;
    std::uint32_t particleSlotsDrawn = 0;
    std::uint32_t particleEmittersDropped = 0;
    std::uint32_t particleUpdatePassExecuted = 0;
    /// Decals laid over the scene this frame, decals left out (past the
    /// quality's limit, without a picture slot, or that cannot be placed),
    /// and pictures copied into the decals' texture array.
    std::uint32_t decalsDrawn = 0;
    std::uint32_t decalsDropped = 0;
    std::uint32_t decalPicturesCopied = 0;
    std::uint32_t indexedDrawCalls      = 0;
    std::uint32_t nonIndexedDrawCalls   = 0;
    std::uint32_t lastIndexedIndexCount = 0;
    std::uint32_t presentCalls          = 0;
    std::uint32_t shadowPassDrawCalls   = 0;
    std::uint32_t mainPassDrawCalls     = 0;
    /// Depth-only draws before the opaque pass; they run with ambient
    /// occlusion only.
    std::uint32_t depthPrepassDrawCalls = 0;
    std::uint32_t shadowResourceCreationCount   = 0;
    std::uint32_t shadowResourceRecreationCount = 0;
    std::uint32_t shadowMapWidth        = 0;
    std::uint32_t shadowMapHeight       = 0;
    std::uint32_t shadowCascades        = 0; ///< Layers of the shadow map, one per cascade.
    std::uint32_t shadowPassExecuted    = 0;
    std::uint32_t shadowSamplingEnabled = 0;
    std::uint32_t invalidNormalTransformDraws = 0;
    std::uint32_t additionalFrameSubmitsRejected = 0;
    std::uint32_t transparentDrawCalls  = 0;
    std::uint32_t localLightsUploaded   = 0;
    std::uint32_t localLightsDropped    = 0;
    /// Local light passes that ran, and those that also sorted the lights
    /// into the clusters of the view.
    std::uint32_t localLightPassExecuted = 0;
    std::uint32_t localLightClustersBuilt = 0;
    /// Local lights whose shadows were drawn this frame, those that cast
    /// shadows but found no layer left, the layers and caster draws of the
    /// local shadow pass, the passes that ran, and the times the map was
    /// made.
    std::uint32_t localShadowLightsDrawn = 0;
    std::uint32_t localShadowLightsDropped = 0;
    std::uint32_t localShadowLayersDrawn = 0;
    /// Of those layers, the ones kept as they were drawn the frame before,
    /// since their light and casters had not changed.
    std::uint32_t localShadowLayersReused = 0;
    /// Layers given out this frame at half or a quarter of their size, for
    /// lights that the view shows small.
    std::uint32_t localShadowLayersScaled = 0;
    std::uint32_t localShadowDrawCalls = 0;
    std::uint32_t localShadowPassExecuted = 0;
    std::uint32_t localShadowMapCreations = 0;
    /// The irradiance volume: probes drawn this frame and their scene and
    /// sun shadow draws, the times a new set of probes was finished, and
    /// whether the scene read the volume.
    std::uint32_t irradianceProbesDrawn = 0;
    std::uint32_t irradianceDrawCalls = 0;
    std::uint32_t irradianceShadowDrawCalls = 0;
    std::uint32_t irradianceVolumeUpdates = 0;
    std::uint32_t irradianceVolumeRead = 0;
    /// Depth of field passes that ran this frame, and the size the blur was
    /// gathered at.
    std::uint32_t depthOfFieldPassExecuted = 0;
    std::uint32_t depthOfFieldWidth = 0;
    std::uint32_t depthOfFieldHeight = 0;
    /// Motion blur passes that ran this frame, and the side of its tiles in
    /// pixels.
    std::uint32_t motionBlurPassExecuted = 0;
    std::uint32_t motionBlurTileSize = 0;
    /// Tone map passes that graded the colour this frame, and those that
    /// also read a look table.
    std::uint32_t colorGradingApplied = 0;
    std::uint32_t lookTableApplied = 0;
    /// Tone map passes that added a vignette, grain or chromatic aberration.
    std::uint32_t lensEffectsApplied = 0;
    std::uint32_t skyPassExecuted       = 0;
    std::uint32_t toneMapPassExecuted   = 0;
    /// SMAA passes that ran after tone mapping this frame.
    std::uint32_t smaaPassExecuted      = 0;
    /// Bloom passes that ran before tone mapping this frame, and the levels
    /// they halved the scene into.
    std::uint32_t bloomPassExecuted     = 0;
    std::uint32_t bloomLevels           = 0;
    /// Opaque passes that also wrote the inputs of screen-space reflections.
    std::uint32_t reflectionInputsWritten = 0;
    /// Screen-space reflection traces this frame, and the size they traced
    /// at; 0 when they did not run.
    std::uint32_t screenSpaceReflectionPassExecuted = 0;
    std::uint32_t screenSpaceReflectionWidth = 0;
    std::uint32_t screenSpaceReflectionHeight = 0;
    /// Auto exposure passes that measured the scene this frame.
    std::uint32_t autoExposurePassExecuted = 0;
    /// GTAO passes that ran before the opaque draws this frame, and the size
    /// they searched at; 0 when ambient occlusion did not run.
    std::uint32_t ambientOcclusionPassExecuted = 0;
    std::uint32_t ambientOcclusionWidth  = 0;
    std::uint32_t ambientOcclusionHeight = 0;
    /// Contact shadow traces this frame, and the size they traced at; 0
    /// when they did not run.
    std::uint32_t contactShadowPassExecuted = 0;
    std::uint32_t contactShadowWidth = 0;
    std::uint32_t contactShadowHeight = 0;
    /// Volumetric fog passes this frame, and the cells of their grid; 0
    /// when the fog did not run.
    std::uint32_t volumetricFogPassExecuted = 0;
    std::uint32_t volumetricFogWidth = 0;
    std::uint32_t volumetricFogHeight = 0;
    std::uint32_t volumetricFogSlices = 0;
    /// Opaque passes that wrote motion vectors, and temporal anti-aliasing
    /// resolves this frame.
    std::uint32_t motionVectorsWritten = 0;
    std::uint32_t temporalAAPassExecuted = 0;
    /// Times the sky environment maps were drawn this frame. They are drawn
    /// only when the sky, the sun, the fog or their size changed.
    std::uint32_t environmentMapUpdates = 0;
    /// Times the reflection probe was drawn this frame, and its draw calls.
    /// They are not counted with the camera's draws above.
    std::uint32_t reflectionProbeUpdates = 0;
    std::uint32_t reflectionProbeDrawCalls = 0;
    std::uint32_t shadowCameraFitted    = 0;
    /// Offscreen scene size; 0 when the scene is drawn to the back buffer.
    std::uint32_t sceneTargetWidth      = 0;
    std::uint32_t sceneTargetHeight     = 0;
    std::uint64_t gpuSubmissionSerial = 0;
    std::uint64_t gpuCompletedSerial = 0;
    std::uint64_t gpuTargetedWaitCount = 0;
    std::uint64_t gpuDeviceWideWaitCount = 0;
    std::uint64_t gpuTimelinePollCount = 0;
    std::uint64_t gpuTimelineSignalCount = 0;
};

enum class RenderCaptureResult : std::uint8_t
{
    kSuccess,
    kNotInitialized,
    kBackBufferUnavailable,
    kUnsupportedFormat,
    kCopyFailed,
};

class DiligentNativeResourceOwner;

// ─── DiligentRenderBackend ────────────────────────────────────────────

/// Concrete IRenderBackend implementation. Non-copyable, non-movable.
class DiligentRenderBackend final : public IRenderBackend, public IRenderOverlaySubmission
{
public:
    DiligentRenderBackend();
    explicit DiligentRenderBackend(RenderBackendConfig cfg);
    ~DiligentRenderBackend() override;

    DiligentRenderBackend(const DiligentRenderBackend&)            = delete;
    DiligentRenderBackend& operator=(const DiligentRenderBackend&) = delete;
    DiligentRenderBackend(DiligentRenderBackend&&)                 = delete;
    DiligentRenderBackend& operator=(DiligentRenderBackend&&)      = delete;

    // ── IRenderBackend: lifecycle ───────────────────────────────
    [[nodiscard]] bool Initialize(const SwapchainDesc& desc) override;
    [[nodiscard]] bool InitializeView(const SwapchainDesc& desc, IRenderBackend& owner) override;
    void               Shutdown() override;
    void               OnResize(std::uint32_t width,
                                 std::uint32_t height) override;
    void               SetVSync(bool vsync) override;

    // ── IRenderBackend: resource upload ───────────────────────────
    [[nodiscard]] World::MeshId     CreateMesh    (const MeshAsset&)       override;
    [[nodiscard]] World::MaterialId CreateMaterial(const MaterialRuntime&) override;
    void                            DestroyMesh    (World::MeshId)         override;
    void                            DestroyMaterial(World::MaterialId)     override;

    [[nodiscard]] ::SagaEngine::Render::TextureHandle
        CreateTexture(uint32_t width, uint32_t height,
                      const uint8_t* rgba) override;
    [[nodiscard]] ::SagaEngine::Render::TextureHandle
        UploadTexture(const TextureUploadDesc& desc) override;
    void DestroyTexture(::SagaEngine::Render::TextureHandle tex) override;

    // ── IRenderBackend: per-frame submission ────────────────────
    void BeginFrame() override;
    void Submit(const Scene::Camera&     camera,
                const Scene::RenderView& view) override;
    void EndFrame() override;

    // ── IRenderBackend: quality ─────────────────────────────────
    void SetQualitySettings(const Quality::RenderQualitySettings& settings) override;
    [[nodiscard]] Quality::RenderQualityReport QualityReport() const override;

    // ── IRenderBackend: GPU timings ─────────────────────────────
    [[nodiscard]] ::SagaEngine::Graphics::GraphicsGpuTimingReport GpuPassTimings() const override;

    // ── Overlay rendering ──────────────────────────────────────

    [[nodiscard]] bool InitOverlayRendering();
    [[nodiscard]] RenderOverlayTextureHandle CreateOverlayTexture(
        const RenderOverlayTextureDesc& desc,
        const std::uint8_t* rgbaPixels);
    void DestroyOverlayTexture(RenderOverlayTextureHandle texture);
    void RenderOverlayFrame(const RenderOverlayFrame& frame);
    void ShutdownOverlayRendering();
    [[nodiscard]] RenderOverlaySubmissionResult InitializeOverlay() override;
    [[nodiscard]] RenderOverlayTextureHandle CreateOverlayTextureResource(
        const RenderOverlayTextureDesc& desc, const std::uint8_t* rgbaPixels) override;
    void DestroyOverlayTextureResource(RenderOverlayTextureHandle texture) override;
    [[nodiscard]] RenderOverlaySubmissionResult SubmitOverlayFrame(
        const ::SagaEngine::Render::Backend::RenderOverlayFrame& frame) override;
    void ShutdownOverlay() override;

    // ── Diagnostics ─────────────────────────────────────────────

    /// API that actually got picked at Initialize time.
    [[nodiscard]] GraphicsBackendAPI SelectedAPI()   const noexcept;

    /// Monotonically increasing frame index — one bump per successful
    /// EndFrame. Useful for asserting frame pumping in integration tests.
    [[nodiscard]] std::uint64_t      FrameIndex()    const noexcept;

    [[nodiscard]] bool               IsInitialized() const noexcept;

    [[nodiscard]] RenderFrameDiagnostics LastFrameDiagnostics() const noexcept;

    [[nodiscard]]
    ::SagaEngine::Graphics::Backends::Diligent::Runtime::DiligentGraphicsRuntime&
    RuntimeForIntegrationTesting() noexcept;
    [[nodiscard]] bool CaptureCurrentColorFrame(
        RenderFrameCapture& outCapture) override;
    /// Same capture, with the reason when it fails (GPU tests report it).
    [[nodiscard]] RenderCaptureResult CaptureCurrentColorFrameWithResult(
        RenderFrameCapture& outCapture);

private:
    bool InitializeTarget(const SwapchainDesc& desc, DiligentRenderBackend* owner);
    struct Impl;
    std::unique_ptr<Impl> m_Impl;
};

} // namespace SagaEngine::Render::Backend
