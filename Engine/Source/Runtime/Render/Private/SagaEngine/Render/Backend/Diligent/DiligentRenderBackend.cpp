// SPDX-License-Identifier: MPL-2.0
/// @file DiligentRenderBackend.cpp
/// @brief Diligent render backend lifecycle and factory entry points.

#include "SagaEngine/Render/Backend/Diligent/DiligentRenderBackendPrivate.h"
#include "SagaEngine/Platform/IWindow.h"

namespace SagaEngine::Render::Backend
{

namespace
{

[[nodiscard]] Quality::RenderAdapterClass ToAdapterClass(Diligent::ADAPTER_TYPE type) noexcept
{
    switch (type)
    {
    case Diligent::ADAPTER_TYPE_DISCRETE:
        return Quality::RenderAdapterClass::Discrete;
    case Diligent::ADAPTER_TYPE_INTEGRATED:
        return Quality::RenderAdapterClass::Integrated;
    case Diligent::ADAPTER_TYPE_SOFTWARE:
        return Quality::RenderAdapterClass::Software;
    default:
        return Quality::RenderAdapterClass::Unknown;
    }
}

/// Clamps `requested` against the device (when one exists) and frees the
/// GPU resources of any group that is now off.
void ApplyQuality(DiligentBackendState& impl, const Quality::RenderQualitySettings& requested)
{
    Quality::RenderQualityLimits limits{};
    if (impl.runtime && impl.runtime->IsInitialized() && impl.runtime->Device())
        limits.maxTexture2DSize =
            impl.runtime->Device()->GetAdapterInfo().Texture.MaxTexture2DDimension;

    auto& report = impl.quality;
    report.requested = requested;
    report.adjustments = Quality::kRenderQualityUnchanged;
    report.applied = Quality::ClampRenderQualitySettings(requested, limits, report.adjustments);

    if (!report.applied.shadows.enabled)
        DestroyShadowMap(impl);
    if (!report.applied.localShadows.enabled)
        DestroyLocalShadowMap(impl);
    if (!report.applied.particles.enabled)
        DestroyParticleResources(impl);
    if (!report.applied.decals.enabled)
        DestroyDecalResources(impl);
    if (!report.applied.indirectLight.enabled)
        DestroyIrradianceVolume(impl, false);
    if (!report.applied.depthOfField.enabled)
        DestroyDepthOfFieldResources(impl, false);
    if (report.applied.antiAliasing.mode != Quality::AntiAliasingMode::Smaa)
        DestroySmaaResources(impl);
    if (!report.applied.motionBlur.enabled)
        DestroyMotionBlurResources(impl, false);
    // Motion blur keeps the motion vectors without temporal anti-aliasing.
    if (report.applied.antiAliasing.mode != Quality::AntiAliasingMode::Taa &&
        !report.applied.motionBlur.enabled)
        DestroyTemporalAAResources(impl, true);
    if (report.applied.reflections.environmentSize == 0u)
        DestroyEnvironmentResources(impl, false);
    if (!report.applied.ambientOcclusion.enabled)
        DestroyAmbientOcclusionResources(impl, true);
    if (!report.applied.contactShadows.enabled)
        DestroyContactShadowResources(impl, true);
    if (!report.applied.volumetricFog.enabled)
        DestroyVolumetricFogResources(impl, true);
    if (!report.applied.bloom.enabled)
        DestroyBloomResources(impl, true);
    if (!report.applied.screenSpaceReflections.enabled)
    {
        DestroyScreenSpaceReflectionResources(impl, true);
        ReleaseReflectionInputs(impl);
    }
}

} // namespace

std::string_view ToString(GraphicsBackendAPI api) noexcept
{
    switch (api)
    {
        case GraphicsBackendAPI::kAuto:   return "Auto";
        case GraphicsBackendAPI::kNativePrimary:  return "D3D12";
        case GraphicsBackendAPI::kNativePortable: return "Vulkan";
        case GraphicsBackendAPI::kNativeLegacy:  return "D3D11";
        case GraphicsBackendAPI::kCompatibility: return "OpenGL";
    }
    return "Unknown";
}

DiligentRenderBackend::DiligentRenderBackend()
    : m_Impl(std::make_unique<Impl>())
{
    m_Impl->runtime =
        std::make_unique<DiligentRuntime::DiligentGraphicsRuntime>();
}

DiligentRenderBackend::DiligentRenderBackend(RenderBackendConfig cfg)
    : m_Impl(std::make_unique<Impl>())
{
    m_Impl->config = cfg;
    m_Impl->runtime =
        std::make_unique<DiligentRuntime::DiligentGraphicsRuntime>();
}

DiligentRenderBackend::~DiligentRenderBackend()
{
    try { Shutdown(); } catch (...) {}
}

// ─── Lifecycle ───────────────────────────────────────────────────────

bool DiligentRenderBackend::Initialize(const SwapchainDesc& desc)
{
    return InitializeTarget(desc, nullptr);
}

bool DiligentRenderBackend::InitializeView(const SwapchainDesc& desc, IRenderBackend& owner)
{
    auto* source = dynamic_cast<DiligentRenderBackend*>(&owner);
    return source && source != this && source->m_Impl->rendererInitialized &&
        InitializeTarget(desc, source);
}

bool DiligentRenderBackend::InitializeTarget(const SwapchainDesc& desc, DiligentRenderBackend* owner)
{
    if (m_Impl->rendererInitialized) return true;
    if (m_Impl->runtime->IsInitialized())
    {
        Shutdown();
    }

    m_Impl->gpuValidation = m_Impl->config.enableValidation;

    if (!m_Impl->runtime->Initialize(m_Impl->config, desc, owner ? owner->m_Impl->runtime.get() : nullptr))
    {
        return false;
    }
    auto rollback = [this]() {
        Shutdown();
        return false;
    };

    std::string msg = "Initialized with ";
    msg += ToString(m_Impl->runtime->Status().selectedAPI);
    msg += " (";
    msg += std::to_string(desc.width);
    msg += "x";
    msg += std::to_string(desc.height);
    msg += ")";
    LOG_CAT_INFO(Render, msg.c_str());

    // ── Graphics adapter ─────────────────────────────────────────────
    // The one adapter over this runtime. The scene targets and every render
    // graph pass live on it.
    m_Impl->graphics = std::make_unique<GfxDiligent::DiligentGraphicsBackend>(*m_Impl->runtime);
    if (!m_Impl->graphics->Initialize(Gfx::RenderBackendDesc{}, Gfx::SwapchainDesc{}))
    {
        LOG_CAT_ERROR(Render, "Graphics adapter over the render runtime failed to start");
        return rollback();
    }
    if (!CreateToneMapResources(*m_Impl) || !CreateSceneDrawResources(*m_Impl) ||
        !CreateLocalLightResources(*m_Impl))
    {
        return rollback();
    }

    // ── Quality ──────────────────────────────────────────────────────
    {
        const auto& adapter = m_Impl->runtime->Device()->GetAdapterInfo();
        m_Impl->quality.adapter = ToAdapterClass(adapter.Type);
        m_Impl->quality.recommended = Quality::RecommendRenderQualityPreset(
            m_Impl->quality.adapter);
        // Settings chosen before Initialize now meet the real device limits.
        ApplyQuality(*m_Impl, m_Impl->quality.requested);
    }

    LOG_CAT_INFO(Render, "Diligent render backend ready");
    m_Impl->rendererInitialized = true;
    return true;
}

void DiligentRenderBackend::Shutdown()
{
    if (!m_Impl || !m_Impl->runtime)
    {
        return;
    }
    if (!m_Impl->runtime->IsInitialized() && !m_Impl->rendererInitialized)
    {
        return;
    }

    ShutdownOverlayRendering();

    // Meshes and textures are adapter resources; they go back to it before
    // it shuts down, after the binding sets that read textures.
    if (m_Impl->graphics)
    {
        DestroyDepthPrepassResources(*m_Impl);
        DestroyParticleResources(*m_Impl);
        DestroyDecalResources(*m_Impl);
        DestroySceneDrawResources(*m_Impl);
        DestroyShadowPassResources(*m_Impl);
        DestroyShadowMap(*m_Impl);
        DestroyLocalShadowMap(*m_Impl);
        for (auto& [id, mesh] : m_Impl->meshCache)
        {
            (void)id;
            for (std::uint8_t level = 0; level < mesh.lodCount; ++level)
            {
                m_Impl->graphics->DestroyBuffer(mesh.lods[level].vertexBuffer);
                if (mesh.lods[level].indexBuffer.IsValid())
                    m_Impl->graphics->DestroyBuffer(mesh.lods[level].indexBuffer);
            }
        }
        for (auto& [handle, texture] : m_Impl->textureCache)
        {
            (void)handle;
            m_Impl->graphics->DestroyTexture(texture.texture);
        }
    }
    m_Impl->meshCache.clear();
    m_Impl->materialCache.clear();
    m_Impl->debugPass = {};
    m_Impl->textureCache.clear();
    m_Impl->frameCapture.Reset();

    // The adapter's objects go before the adapter, the adapter before the
    // runtime it sits on.
    m_Impl->frameGraph.Clear();
    if (m_Impl->graphics)
    {
        m_Impl->graphExecutor.ReleasePooledTextures(*m_Impl->graphics);
        ReleaseHdrTarget(*m_Impl);
        DestroyAmbientOcclusionResources(*m_Impl, true);
        DestroyContactShadowResources(*m_Impl, true);
        DestroyVolumetricFogResources(*m_Impl, true);
        DestroyTemporalAAResources(*m_Impl, true);
        DestroyLocalLightResources(*m_Impl);
        DestroyIrradianceVolume(*m_Impl, true);
        DestroyDepthOfFieldResources(*m_Impl, true);
        DestroyMotionBlurResources(*m_Impl, true);
        DestroyBloomResources(*m_Impl, true);
        DestroyAutoExposureResources(*m_Impl, true);
        DestroyScreenSpaceReflectionResources(*m_Impl, true);
        DestroySmaaResources(*m_Impl);
        DestroyEnvironmentResources(*m_Impl, true);
        DestroyToneMapResources(*m_Impl);
        m_Impl->graphics->Shutdown();
        m_Impl->graphics.reset();
    }
    m_Impl->hdrTarget = {};

    m_Impl->runtime->Shutdown();
    m_Impl->rendererInitialized = false;

    LOG_CAT_INFO(Render, "Shutdown complete");
}

void DiligentRenderBackend::SetVSync(const bool vsync)
{
    m_Impl->runtime->SetVSync(vsync);
}

void DiligentRenderBackend::OnResize(std::uint32_t width, std::uint32_t height)
{
    if (!m_Impl->runtime->IsInitialized() || !m_Impl->runtime->SwapChain())
        return;
    if (width == 0 || height == 0) return;
    m_Impl->frameCapture.Reset();
    const auto oldFrameSlotCount = m_Impl->runtime->FrameSlotCount();
    m_Impl->runtime->Resize(width, height);

    const auto newFrameSlotCount = m_Impl->runtime->FrameSlotCount();
    if (newFrameSlotCount == oldFrameSlotCount)
    {
        return;
    }

    if (m_Impl->overlayRenderer.IsReady())
    {
        (void)m_Impl->overlayRenderer.ReconfigureFrameSlots(
            newFrameSlotCount);
    }
}

// ─── Quality ─────────────────────────────────────────────────────────

void DiligentRenderBackend::SetQualitySettings(const Quality::RenderQualitySettings& settings)
{
    ApplyQuality(*m_Impl, settings);
}

Quality::RenderQualityReport DiligentRenderBackend::QualityReport() const
{
    return m_Impl->quality;
}

::SagaEngine::Graphics::GraphicsGpuTimingReport DiligentRenderBackend::GpuPassTimings() const
{
    return m_Impl && m_Impl->graphics ? m_Impl->graphics->GpuTimings()
                                      : ::SagaEngine::Graphics::GraphicsGpuTimingReport{};
}

// ─── Resource upload ─────────────────────────────────────────────────

GraphicsBackendAPI DiligentRenderBackend::SelectedAPI() const noexcept
{
    return m_Impl && m_Impl->runtime
        ? m_Impl->runtime->Status().selectedAPI
        : GraphicsBackendAPI::kAuto;
}

std::uint64_t DiligentRenderBackend::FrameIndex() const noexcept
{
    return m_Impl && m_Impl->runtime ? m_Impl->runtime->Status().frameIndex
                                     : 0ull;
}

bool DiligentRenderBackend::IsInitialized() const noexcept
{
    return m_Impl && m_Impl->runtime && m_Impl->runtime->IsInitialized();
}

::SagaEngine::Graphics::Backends::Diligent::Runtime::DiligentGraphicsRuntime&
DiligentRenderBackend::RuntimeForIntegrationTesting() noexcept
{
    return *m_Impl->runtime;
}

RenderFrameDiagnostics DiligentRenderBackend::LastFrameDiagnostics() const noexcept
{
    return m_Impl ? m_Impl->lastFrameDiagnostics : RenderFrameDiagnostics{};
}

// ─── Public factory surface ─────────────────────────────────────────

std::unique_ptr<IRenderBackend> CreateRenderBackend()
{
    return std::make_unique<DiligentRenderBackend>();
}

std::unique_ptr<IRenderBackend> CreateRenderBackend(
    RenderBackendConfig config)
{
    return std::make_unique<DiligentRenderBackend>(config);
}

RenderBackendStatus GetRenderBackendStatus(
    const IRenderBackend& backend) noexcept
{
    const auto* diligent = dynamic_cast<const DiligentRenderBackend*>(&backend);
    if (!diligent)
    {
        return {};
    }

    return {
        diligent->SelectedAPI(),
        diligent->FrameIndex(),
        diligent->IsInitialized(),
    };
}


} // namespace SagaEngine::Render::Backend
