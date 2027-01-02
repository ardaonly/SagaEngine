// SPDX-License-Identifier: MPL-2.0
/// @file IRenderBackend.h
/// @brief Abstract seam between the API-agnostic render world and a concrete
///        graphics backend.
///
/// Layer  : SagaEngine / Render / Backend
/// Purpose: The entire pipeline above this interface (RenderWorld, culling,
///          LOD, RenderView) is pure CPU-side data. This header is the one
///          place that knows "eventually someone turns DrawItems into GPU
///          calls". A null backend can let tests and headless tools run the
///          full pipeline without GPU ownership.
///
/// Design rules:
///   - No vendor or native graphics API types in this header. Only engine
///     types.
///   - The interface is deliberately minimal. Shader binding tables,
///     command recording, resource heaps — all of that lives behind the
///     concrete backend implementation. The backend receives an
///     already-built RenderView and decides how to submit it.
///   - Resource upload is one-shot calls (CreateMesh, CreateMaterial).
///     Streaming / async uploads are backend-internal concerns layered
///     on top of these primitives later.

#pragma once

#include "SagaEngine/Graphics/Backend/GraphicsGpuTiming.h"
#include "SagaEngine/Render/Quality/RenderQualitySettings.h"
#include "SagaEngine/Render/Scene/Camera.h"
#include "SagaEngine/Render/Scene/RenderView.h"
#include "SagaEngine/Render/World/RenderEntity.h"

#include <cstdint>
#include <vector>

// Forward declare to avoid pulling MeshAsset / Material into every TU that
// only wants the abstract interface.
namespace SagaEngine::Render
{
struct MeshAsset;
struct MaterialAsset;
struct MaterialRuntime;
enum class TextureHandle : std::uint32_t;
}

namespace SagaEngine::Render::Backend
{

namespace World = ::SagaEngine::Render::World;
namespace Scene = ::SagaEngine::Render::Scene;

// ─── Descriptors ──────────────────────────────────────────────────────

/// Presentation target description. The backend allocates swapchain
/// resources from this.
struct SwapchainDesc
{
    void*         nativeWindow = nullptr;   ///< Saga::NativeWindowHandle* from IWindow.
    std::uint32_t width        = 0;
    std::uint32_t height       = 0;
    bool          vsync        = true;
    bool          hdr          = false;
};

/// Renderer-owned RGBA8 frame readback used by integration evidence and
/// tooling. Backends that cannot read the current color target return false.
struct RenderFrameCapture
{
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::uint32_t rowPitch = 0;
    std::vector<std::uint8_t> pixels;
};

/// How texel values are interpreted when sampled. Colour data authored in
/// image editors (albedo, emissive) is sRGB; data maps (normal, MRA) are linear.
enum class TextureColorSpace : std::uint8_t
{
    Linear = 0,
    Srgb   = 1,
};

/// RGBA8 texture upload request.
struct TextureUploadDesc
{
    std::uint32_t       width  = 0;
    std::uint32_t       height = 0;
    const std::uint8_t* rgba   = nullptr;  ///< width * height * 4 bytes.
    TextureColorSpace   colorSpace   = TextureColorSpace::Srgb;
    bool                generateMips = true;
};

// ─── Interface ────────────────────────────────────────────────────────

/// One-renderer-per-process interface. Concrete implementations live behind
/// backend factory functions and private adapter code.
class IRenderBackend
{
public:
    virtual ~IRenderBackend() = default;

    // ── Lifecycle ────────────────────────────────────────────────

    [[nodiscard]] virtual bool Initialize(const SwapchainDesc& desc) = 0;
    /// A second presentation target on an existing device. Finish a frame
    /// on one backend before beginning a frame on another.
    [[nodiscard]] virtual bool InitializeView(const SwapchainDesc&, IRenderBackend&) { return false; }
    virtual void               Shutdown()                             = 0;

    /// Handle a window resize. Recreates swapchain surfaces.
    virtual void OnResize(std::uint32_t width, std::uint32_t height) = 0;

    /// Waits for the screen between frames, or not, from the next frame on.
    virtual void SetVSync(bool /*vsync*/) {}

    // ── Resource upload ──────────────────────────────────────────

    /// Upload a mesh asset and return the handle the render world will
    /// reference. Returning MeshId::kInvalid means the upload failed.
    [[nodiscard]] virtual World::MeshId CreateMesh(const MeshAsset& asset) = 0;

    /// Upload a material runtime. Returns MaterialId::kInvalid on failure.
    [[nodiscard]] virtual World::MaterialId CreateMaterial(const MaterialRuntime& runtime) = 0;

    virtual void DestroyMesh    (World::MeshId mesh)         = 0;
    virtual void DestroyMaterial(World::MaterialId material) = 0;

    /// Upload a 2D RGBA8 texture. Returns kInvalid on failure.
    /// @param width   Texture width in pixels.
    /// @param height  Texture height in pixels.
    /// @param rgba    Pointer to width*height*4 bytes of RGBA8 pixel data.
    [[nodiscard]] virtual ::SagaEngine::Render::TextureHandle
        CreateTexture(uint32_t width, uint32_t height, const uint8_t* rgba) = 0;

    /// Upload a texture with an explicit colour space and optional mip
    /// chain. Backends without support fall back to the linear, single-mip
    /// CreateTexture above.
    [[nodiscard]] virtual ::SagaEngine::Render::TextureHandle
        UploadTexture(const TextureUploadDesc& desc)
    {
        return CreateTexture(desc.width, desc.height, desc.rgba);
    }

    virtual void DestroyTexture(::SagaEngine::Render::TextureHandle tex) = 0;

    // ── Quality ──────────────────────────────────────────────────

    /// Replaces the cost settings used from the next Submit on. Values the
    /// device cannot honour are clamped; QualityReport() says which.
    virtual void SetQualitySettings(const Quality::RenderQualitySettings&) {}

    /// Requested and applied settings. `supported == false` means this
    /// backend ignores quality settings.
    [[nodiscard]] virtual Quality::RenderQualityReport QualityReport() const { return {}; }

    // ── GPU timings ──────────────────────────────────────────────

    /// GPU milliseconds per pass and per frame, averaged over about half a
    /// second and a few frames behind. `supported == false` means this
    /// backend measures nothing.
    [[nodiscard]] virtual ::SagaEngine::Graphics::GraphicsGpuTimingReport GpuPassTimings() const
    {
        return {};
    }

    // ── Per-frame submission ─────────────────────────────────────

    /// Called once per frame before any Submit(). Gives the backend a
    /// chance to rotate per-frame command allocators, ring buffers, etc.
    virtual void BeginFrame() = 0;

    /// Submit a RenderView captured for one camera. The backend is free
    /// to sort / batch draws internally before recording GPU commands.
    virtual void Submit(const Scene::Camera&      camera,
                          const Scene::RenderView&  view) = 0;

    /// Present any swapchain targets and finish the frame.
    virtual void EndFrame() = 0;

    /// Optional renderer-owned frame readback. This keeps concrete backend
    /// types out of Editor and product integration code.
    [[nodiscard]] virtual bool CaptureCurrentColorFrame(RenderFrameCapture&)
    {
        return false;
    }
};

// ─── Null backend ─────────────────────────────────────────────────────

/// No-op backend used by tests, headless tools, and dedicated-server
/// builds that share the client pipeline. Counts submitted draws so tests
/// can assert on pipeline output without linking a real GPU backend.
class NullRenderBackend final : public IRenderBackend
{
public:
    bool Initialize(const SwapchainDesc&) override { return true; }
    void Shutdown() override {}
    void OnResize(std::uint32_t, std::uint32_t) override {}

    World::MeshId     CreateMesh    (const MeshAsset&)        override { return static_cast<World::MeshId>(m_NextMesh++); }
    World::MaterialId CreateMaterial(const MaterialRuntime&)  override { return static_cast<World::MaterialId>(m_NextMaterial++); }
    void              DestroyMesh    (World::MeshId)          override {}
    void              DestroyMaterial(World::MaterialId)      override {}
    ::SagaEngine::Render::TextureHandle CreateTexture(uint32_t, uint32_t, const uint8_t*) override
    { return static_cast<::SagaEngine::Render::TextureHandle>(m_NextTex++); }
    void              DestroyTexture(::SagaEngine::Render::TextureHandle) override {}

    void BeginFrame() override { m_FrameIndex++; m_LastDrawCount = 0; }
    void Submit(const Scene::Camera&, const Scene::RenderView& view) override
    {
        m_LastDrawCount += view.DrawCount();
    }
    void EndFrame() override {}

    void SetQualitySettings(const Quality::RenderQualitySettings& settings) override
    {
        m_Quality = {};
        m_Quality.supported = true;
        m_Quality.requested = settings;
        m_Quality.applied = Quality::ClampRenderQualitySettings(settings,
                                                                Quality::RenderQualityLimits{},
                                                                m_Quality.adjustments);
    }
    [[nodiscard]] Quality::RenderQualityReport QualityReport() const override { return m_Quality; }

    // Diagnostic readout.
    [[nodiscard]] std::uint64_t FrameIndex()    const noexcept { return m_FrameIndex; }
    [[nodiscard]] std::size_t   LastDrawCount() const noexcept { return m_LastDrawCount; }

private:
    std::uint64_t m_FrameIndex     = 0;
    std::size_t   m_LastDrawCount  = 0;
    std::uint32_t m_NextMesh       = 1;
    std::uint32_t m_NextMaterial   = 1;
    std::uint32_t m_NextTex        = 1;
    Quality::RenderQualityReport m_Quality = [] {
        Quality::RenderQualityReport report{};
        report.supported = true;
        return report;
    }();
};

} // namespace SagaEngine::Render::Backend
