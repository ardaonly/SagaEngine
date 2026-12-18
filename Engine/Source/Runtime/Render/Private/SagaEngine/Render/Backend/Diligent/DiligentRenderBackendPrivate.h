// SPDX-License-Identifier: MPL-2.0
/// @file DiligentRenderBackendPrivate.h
/// @brief Private shared state for the Diligent render backend split.

#pragma once

#include "SagaEngine/Core/Log/LogCategories.h"
#include "SagaEngine/Graphics/Backends/Diligent/DiligentGraphicsBackend.h"
#include "SagaEngine/Graphics/Backends/Diligent/Runtime/DiligentGraphicsRuntime.h"
#include "SagaEngine/Render/Backend/Diligent/DiligentDebugDraw.h"
#include "SagaEngine/Render/Backend/Diligent/DiligentFrameCapture.h"
#include "SagaEngine/Render/Backend/Diligent/DiligentFrameSlotTracker.h"
#include "SagaEngine/Render/Backend/Diligent/DiligentGpuTimeline.h"
#include "SagaEngine/Render/Backend/Diligent/DiligentNativeResourceOwner.h"
#include "SagaEngine/Render/Backend/Diligent/DiligentOverlayRenderer.h"
#include "SagaEngine/Render/Backend/Diligent/DiligentPipelineCache.h"
#include "SagaEngine/Render/Backend/Diligent/DiligentRenderBackend.h"
#include "SagaEngine/Render/Backend/Diligent/DiligentSceneConstants.h"
#include "SagaEngine/Render/Backend/Diligent/DiligentShadowFrustum.h"
#include "SagaEngine/Render/Materials/Material.h"
#include "SagaEngine/Render/Materials/MeshAsset.h"
#include "SagaEngine/Render/RenderGraph/RenderGraph.h"
#include "SagaEngine/Render/RenderGraph/RenderGraphFrameExecutor.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

// Diligent's PlatformDefinitions.h defines D3D12_SUPPORTED, D3D11_SUPPORTED,
// VULKAN_SUPPORTED, GL_SUPPORTED. Define the platform/API switches before the
// Diligent headers so every split translation unit sees the same backend set.
#if defined(_WIN32)
#   ifndef D3D12_SUPPORTED
#       define D3D12_SUPPORTED  1
#   endif
#   ifndef VULKAN_SUPPORTED
#       define VULKAN_SUPPORTED 1
#   endif
#   ifndef PLATFORM_WIN32
#       define PLATFORM_WIN32   1
#   endif
#elif defined(__linux__)
#   ifndef VULKAN_SUPPORTED
#       define VULKAN_SUPPORTED 1
#   endif
#   ifndef GL_SUPPORTED
#       define GL_SUPPORTED     1
#   endif
#   ifndef PLATFORM_LINUX
#       define PLATFORM_LINUX   1
#   endif
#elif defined(__APPLE__)
#   ifndef VULKAN_SUPPORTED
#       define VULKAN_SUPPORTED 1
#   endif
#   ifndef PLATFORM_MACOS
#       define PLATFORM_MACOS   1
#   endif
#endif

#include "RefCntAutoPtr.hpp"
#include "RenderDevice.h"
#include "DeviceContext.h"
#include "SwapChain.h"
#include "Texture.h"
#include "PipelineState.h"
#include "ShaderResourceBinding.h"
#include "MapHelper.hpp"

namespace SagaEngine::Render::Backend
{

namespace Gfx = ::SagaEngine::Graphics;
namespace GfxDiligent = ::SagaEngine::Graphics::Backends::Diligent;
namespace DiligentRuntime = ::SagaEngine::Graphics::Backends::Diligent::Runtime;

struct MeshGPU
{
    Gfx::BufferHandle vertexBuffer;
    Gfx::BufferHandle indexBuffer;
    Diligent::Uint32  vertexStride = 0;
    Diligent::Uint32  vertexCount  = 0;
    Diligent::Uint32  indexCount   = 0;
};

struct TextureGPU
{
    Gfx::TextureHandle texture;
};

struct TextureHandleHash
{
    std::size_t operator()(TextureHandle id) const noexcept
    { return std::hash<std::uint32_t>{}(static_cast<std::uint32_t>(id)); }
};

/// Shader variables of one material binding, looked up once when the
/// binding is created. Pointers stay valid while the binding is live.
struct SceneBindingVariables
{
    Diligent::IShaderResourceVariable* albedo   = nullptr;
    Diligent::IShaderResourceVariable* normal   = nullptr;
    Diligent::IShaderResourceVariable* mra      = nullptr;
    Diligent::IShaderResourceVariable* emissive = nullptr;
    Diligent::IShaderResourceVariable* shadow   = nullptr;
    Diligent::IShaderResourceVariable* envSpecular   = nullptr;
    Diligent::IShaderResourceVariable* envIrradiance = nullptr;
    Diligent::IShaderResourceVariable* probeSpecular   = nullptr;
    Diligent::IShaderResourceVariable* probeIrradiance = nullptr;
};

struct MaterialGPU
{
    DiligentRuntime::NativeShaderBindingHandle binding;
    SceneBindingVariables                      bindingVars{};
    DiligentRuntime::NativeShaderBindingHandle skinnedBinding;
    SceneBindingVariables                      skinnedBindingVars{};
    MaterialRenderQueue renderQueue = MaterialRenderQueue::Opaque;
    MaterialCullMode    cullMode   = MaterialCullMode::Back;
    OpaqueShadingModel  shadingModel = OpaqueShadingModel::Unlit;
    bool                writesDepth = true;
    bool                receivesShadows = true;
    bool                castsShadows = true;
    float               alphaCutoff = 0.5f;
    TextureHandle       albedoTex   = TextureHandle::kInvalid;
    TextureHandle       normalTex   = TextureHandle::kInvalid;
    TextureHandle       mraTex      = TextureHandle::kInvalid;
    TextureHandle       emissiveTex = TextureHandle::kInvalid;
    MaterialVec4        baseColor{1.0f, 1.0f, 1.0f, 1.0f};
    MaterialVec4        emissive{0.0f, 0.0f, 0.0f, 0.0f};
    float               metallic = 0.0f;
    float               roughness = 0.6f;
    float               normalScale = 1.0f;
};

struct MeshIdHash
{
    std::size_t operator()(World::MeshId id) const noexcept
    { return std::hash<std::uint32_t>{}(static_cast<std::uint32_t>(id)); }
};

struct MaterialIdHash
{
    std::size_t operator()(World::MaterialId id) const noexcept
    { return std::hash<std::uint32_t>{}(static_cast<std::uint32_t>(id)); }
};

struct DirectionalShadowSettings
{
    /// Casters up to this far behind the fitted volume (towards the light)
    /// still land in the map.
    float casterPullback = 60.0f;
    /// Biases are in texel widths, so they keep their world size when the
    /// box grows or shrinks (see ComputeShadowBiasParams).
    ShadowBiasTuning bias{};
};

/// 1x1 depth map cleared to the far plane. Bound in place of the shadow map
/// when none exists, because the comparison sampler is not defined on the
/// colour fallback textures.
struct ShadowFallbackResources
{
    Diligent::RefCntAutoPtr<Diligent::ITexture> texture;
    Diligent::RefCntAutoPtr<Diligent::ITextureView> srv;
};

/// The directional shadow map, a Depth32Float texture on the graphics
/// adapter that the shadow pass writes and the scene passes sample.
struct ShadowResources
{
    Gfx::TextureHandle texture{};
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::uint32_t creationCount = 0;
    std::uint32_t recreationCount = 0;
};

/// Graphics adapter objects of the shadow pass. There are four variants:
/// static or skinned casters, each opaque or alpha tested. Everything is
/// made the first time the pass runs.
inline constexpr std::size_t kShadowVariantCount = 4u;

struct ShadowPassResources
{
    struct Pipeline
    {
        std::size_t variant = 0;
        Gfx::CullMode cullMode = Gfx::CullMode::Back;
        Gfx::PipelineHandle handle{};
    };

    /// Binding set of an alpha tested variant for one albedo texture.
    struct AlbedoSet
    {
        std::size_t variant = 0;
        Gfx::TextureHandle albedo{};
        Gfx::BindingSetHandle set{};
    };

    Gfx::ShaderHandle staticVS{};
    Gfx::ShaderHandle skinnedVS{};
    Gfx::ShaderHandle alphaPS{};
    Gfx::SamplerHandle albedoSampler{};
    std::array<Gfx::BindingLayoutHandle, kShadowVariantCount> layouts{};
    /// One set per variant with no albedo; alpha tested casters without an
    /// albedo texture read the white fallback through it.
    std::array<Gfx::BindingSetHandle, kShadowVariantCount> plainSets{};
    std::vector<AlbedoSet> albedoSets;
    std::vector<Pipeline> pipelines;
    bool ready = false;
    bool failed = false;
};

/// Floating-point scene target used while a tone mapper is active. The
/// textures belong to the graphics adapter, so the render graph can read
/// them. The views are borrowed for the scene passes that still draw with
/// the device context (migration debt, see DiligentGraphicsBackend::
/// ResolveNativeTexture).
struct HdrSceneTarget
{
    Gfx::TextureHandle color{};
    Gfx::TextureHandle depth{};
    Diligent::ITextureView* rtv = nullptr;
    Diligent::ITextureView* dsv = nullptr;
    Diligent::TEXTURE_FORMAT colorFormat = Diligent::TEX_FORMAT_RGBA16_FLOAT;
    Diligent::TEXTURE_FORMAT depthFormat = Diligent::TEX_FORMAT_D32_FLOAT;
    std::uint32_t width = 0;
    std::uint32_t height = 0;
};

/// Graphics adapter objects of the tone map pass. The pipelines follow the
/// formats they write, the back buffer's or SMAA's; the binding set follows
/// the HDR scene texture.
struct ToneMapResources
{
    struct Pipeline
    {
        Gfx::ResourceFormat colorFormat = Gfx::ResourceFormat::Unknown;
        Gfx::ResourceFormat depthFormat = Gfx::ResourceFormat::Unknown;
        bool composite = true; ///< Blends over the back buffer; false writes SMAA's input.
        Gfx::PipelineHandle handle{};
    };

    Gfx::ShaderHandle vertexShader{};
    Gfx::ShaderHandle pixelShader{};
    Gfx::SamplerHandle sampler{};
    Gfx::BindingLayoutHandle layout{};
    std::vector<Pipeline> pipelines;
    Gfx::BindingSetHandle bindingSet{};
    Gfx::TextureHandle boundScene{};
};

/// Mirrors cbuffer SagaConstants2 of the environment map passes.
struct EnvironmentConstants
{
    GpuFloat4 zenith{};
    GpuFloat4 horizon{};
    GpuFloat4 ground{};
    GpuFloat4 toSun{}; ///< w: 1 when there is a sun
    GpuFloat4 sun{};   ///< colour times intensity
    GpuFloat4 fog{};   ///< w: strength of the horizon fog
    GpuFloat4 pass{};  ///< face, roughness, source size, source mips
};

/// A cube drawn from some source and the two maps filtered from it: GGX
/// prefiltered light, one roughness per mip, and irradiance.
struct FilteredEnvironment
{
    /// Drawn first, with a full mip chain the filters read from.
    Gfx::TextureHandle source{};
    Gfx::TextureHandle specular{};
    Gfx::TextureHandle irradiance{};
    Gfx::BindingSetHandle filterInputs{};
    Diligent::ITextureView* specularSrv = nullptr;
    Diligent::ITextureView* irradianceSrv = nullptr;
    std::uint32_t size = 0;
    std::uint32_t specularMips = 0;
};

/// The reflection probe's maps, the depth target it is drawn with, and
/// what it was last drawn from.
struct ReflectionProbeResources
{
    FilteredEnvironment maps{};
    Gfx::TextureHandle depth{};
    Diligent::ITextureView* dsv = nullptr;
    std::uint32_t depthSize = 0;

    /// What the probe sees, kept until the view gives a new list.
    std::vector<Scene::DrawItem> items;
    Scene::ReflectionProbeData drawn{};
    EnvironmentConstants drawnSky{};
    bool filled = false;
    /// True when this frame's scene reads the probe.
    bool active = false;
};

/// The sky as cube maps for image based lighting, made on the graphics
/// adapter, and the reflection probe drawn from the scene. The sky maps are
/// made again only when the sky, the sun, the fog or the size changes.
struct EnvironmentResources
{
    Gfx::ShaderHandle vertexShader{};
    Gfx::ShaderHandle skyShader{};
    Gfx::ShaderHandle prefilterShader{};
    Gfx::ShaderHandle irradianceShader{};
    Gfx::BindingLayoutHandle skyLayout{};
    Gfx::BindingLayoutHandle filterLayout{};
    Gfx::PipelineHandle skyPipeline{};
    Gfx::PipelineHandle prefilterPipeline{};
    Gfx::PipelineHandle irradiancePipeline{};
    Gfx::SamplerHandle sampler{};
    Gfx::BindingSetHandle skyInputs{};
    bool sharedReady = false;
    bool sharedFailed = false;

    FilteredEnvironment sky{};
    /// The sky the maps hold; `filled` is false until they hold one.
    EnvironmentConstants source{};
    bool filled = false;
    /// True when this frame's scene reads the maps.
    bool active = false;

    ReflectionProbeResources probe{};

    /// Black 1x1 cube bound in place of both maps when there are none.
    Gfx::TextureHandle fallback{};
    Diligent::ITextureView* fallbackSrv = nullptr;
};

/// Graphics adapter objects of SMAA edge smoothing. Everything is made the
/// first time SMAA runs and released when the quality turns it off.
inline constexpr std::size_t kSmaaPresetCount = 4u;

struct SmaaResources
{
    /// Edge and weight stages of one SMAA preset.
    struct PresetPipelines
    {
        Gfx::ShaderHandle edgeVS{};
        Gfx::ShaderHandle edgePS{};
        Gfx::ShaderHandle weightVS{};
        Gfx::ShaderHandle weightPS{};
        Gfx::PipelineHandle edgePipeline{};
        Gfx::PipelineHandle weightPipeline{};
        bool ready = false;
        bool failed = false;
    };

    struct BlendPipeline
    {
        Gfx::ResourceFormat colorFormat = Gfx::ResourceFormat::Unknown;
        Gfx::PipelineHandle handle{};
    };

    Gfx::ShaderHandle blendVS{};
    Gfx::ShaderHandle blendPS{};
    Gfx::BindingLayoutHandle edgeLayout{};
    Gfx::BindingLayoutHandle weightLayout{};
    Gfx::BindingLayoutHandle blendLayout{};
    Gfx::SamplerHandle linearSampler{};
    Gfx::SamplerHandle pointSampler{};
    Gfx::TextureHandle areaTexture{};
    Gfx::TextureHandle searchTexture{};
    bool sharedReady = false;
    bool sharedFailed = false;
    std::array<PresetPipelines, kSmaaPresetCount> presets{};
    std::vector<BlendPipeline> blendPipelines;

    /// Back buffer sized targets and the binding sets that read them.
    Gfx::TextureHandle color{};
    Gfx::TextureHandle edges{};
    Gfx::TextureHandle weights{};
    Gfx::ResourceFormat colorFormat = Gfx::ResourceFormat::Unknown;
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    Gfx::BindingSetHandle edgeInputs{};
    Gfx::BindingSetHandle weightInputs{};
    Gfx::BindingSetHandle blendInputs{};
};

/// What one frame's SMAA passes use, filled by PrepareSmaa.
struct SmaaFrame
{
    Gfx::TextureHandle color{}; ///< The tone map writes here instead of the back buffer.
    Gfx::ResourceFormat colorFormat = Gfx::ResourceFormat::Unknown;
    Gfx::PipelineHandle edgePipeline{};
    Gfx::PipelineHandle weightPipeline{};
    Gfx::PipelineHandle blendPipeline{};
    Gfx::GraphicsExtent extent{};
    bool linearColor = true;
};

/// Compiled shader objects owned by the backend.
struct SceneShaders
{
    Diligent::RefCntAutoPtr<Diligent::IShader> staticVS;
    Diligent::RefCntAutoPtr<Diligent::IShader> skinnedVS;
    Diligent::RefCntAutoPtr<Diligent::IShader> scenePS;
    Diligent::RefCntAutoPtr<Diligent::IShader> fullscreenVS;
    Diligent::RefCntAutoPtr<Diligent::IShader> skyPS;

    [[nodiscard]] SceneShaderSet View() const noexcept
    {
        return {staticVS.RawPtr(), skinnedVS.RawPtr(), scenePS.RawPtr()};
    }
};

struct FullscreenPipelineEntry
{
    Diligent::TEXTURE_FORMAT colorFormat = Diligent::TEX_FORMAT_UNKNOWN;
    Diligent::TEXTURE_FORMAT depthFormat = Diligent::TEX_FORMAT_UNKNOWN;
    Diligent::RefCntAutoPtr<Diligent::IPipelineState>         pso;
    Diligent::RefCntAutoPtr<Diligent::IShaderResourceBinding> srb;
};

/// Everything the backend owns. Kept at namespace scope (rather than inside
/// the private Impl) so the render passes in DiligentRenderBackendSubmit.cpp
/// can be plain functions that take the state they work on.
[[nodiscard]] inline Quality::RenderQualityReport MakeInitialQualityReport() noexcept
{
    Quality::RenderQualityReport report{};
    report.supported = true;
    report.requested = Quality::MakeRenderQualitySettings(Quality::RenderQualityPreset::High);
    report.applied = report.requested;
    return report;
}

struct DiligentBackendState
{
    RenderBackendConfig                    config{};
    std::unique_ptr<DiligentRuntime::DiligentGraphicsRuntime> runtime;
    /// The graphics adapter over `runtime`. Scene targets and every pass that
    /// already moved into the render graph live here.
    std::unique_ptr<GfxDiligent::DiligentGraphicsBackend> graphics;
    /// Rebuilt every Submit from the passes that moved into it so far.
    RG::RenderGraph frameGraph;
    RG::RenderGraphFrameExecutor graphExecutor;
    ToneMapResources toneMap{};
    SmaaResources smaa{};
    EnvironmentResources environment{};
    DebugDrawPass debugPass;

    Diligent::RefCntAutoPtr<Diligent::IBuffer> frameCB;
    Diligent::RefCntAutoPtr<Diligent::IBuffer> objectCB;
    Diligent::RefCntAutoPtr<Diligent::IBuffer> boneCB;

    SceneShaders       shaders;
    ScenePipelineCache scenePipelines;
    std::vector<FullscreenPipelineEntry> skyPipelines;

    std::unordered_map<World::MeshId, MeshGPU, MeshIdHash>             meshCache;
    std::unordered_map<World::MaterialId, MaterialGPU, MaterialIdHash> materialCache;

    std::unordered_map<TextureHandle, TextureGPU, TextureHandleHash> textureCache;
    std::uint32_t nextTextureId = 1;

    std::uint32_t nextMeshId     = 1;
    std::uint32_t nextMaterialId = 1;

    std::uint64_t frameIndex   = 0;
    bool          shadowSubmitAcceptedThisFrame = false;
    bool          gpuValidation = false;
    bool          rendererInitialized = false;
    RenderFrameDiagnostics currentFrameDiagnostics{};
    RenderFrameDiagnostics lastFrameDiagnostics{};

    DiligentFrameCapture frameCapture;
    DiligentOverlayRenderer overlayRenderer;

    DirectionalShadowSettings shadowSettings{};
    /// Requested and clamped quality. Starts at the High preset.
    Quality::RenderQualityReport quality = MakeInitialQualityReport();
    ShadowResources           shadow{};
    ShadowPassResources       shadowPass{};
    ShadowFallbackResources shadowFallback{};
    HdrSceneTarget            hdrTarget{};

    [[nodiscard]] SceneConstantBuffers ConstantBuffers() const noexcept
    {
        return {frameCB.RawPtr(), objectCB.RawPtr(), boneCB.RawPtr()};
    }
};

struct DiligentRenderBackend::Impl : DiligentBackendState
{
};

/// Times one pass recorded straight on Diligent for as long as it lives, as a
/// GPU timing scope named `name`. Render graph passes are timed by the graph.
class GpuPassTiming final
{
public:
    GpuPassTiming(DiligentBackendState& impl, std::string_view name) : m_Graphics(*impl.graphics)
    {
        m_Graphics.BeginTimingScope(name);
    }
    ~GpuPassTiming() { m_Graphics.EndTimingScope(); }

    GpuPassTiming(const GpuPassTiming&) = delete;
    GpuPassTiming& operator=(const GpuPassTiming&) = delete;

private:
    GfxDiligent::DiligentGraphicsBackend& m_Graphics;
};

// ─── Shared helpers (DiligentSceneShaders.cpp) ─────────────────────────

/// Compiles every scene/post shader into `shaders`. Returns false and logs
/// on the first failure.
[[nodiscard]] bool CompileSceneShaders(Diligent::IRenderDevice& device,
                                       SceneShaders& shaders);

/// HLSL of the fullscreen triangle and of the tone map, for the shaders the
/// graphics adapter compiles.
[[nodiscard]] const char* FullscreenVertexShaderSource() noexcept;
[[nodiscard]] const char* ToneMapPixelShaderSource() noexcept;

/// Looks up the scene texture variables of a freshly created binding.
[[nodiscard]] SceneBindingVariables LookupSceneBindingVariables(
    Diligent::IShaderResourceBinding* srb) noexcept;

// ─── Shared helpers (DiligentRenderBackendResources.cpp) ───────────────

/// Makes the directional shadow map `resolution` texels square, replacing
/// one of another size.
[[nodiscard]] bool EnsureShadowMap(DiligentBackendState& impl, std::uint32_t resolution);

/// Destroys the shadow map on the graphics adapter and forgets its counts.
void DestroyShadowMap(DiligentBackendState& impl) noexcept;

/// Creates the 1x1 depth map, cleared to the far plane, that stands in for
/// the shadow map when none exists. Safe to call every frame.
[[nodiscard]] bool EnsureShadowFallback(DiligentBackendState& impl, Diligent::IDeviceContext* ctx);

/// Destroys the HDR scene target on the graphics adapter, and the tone map
/// binding set that reads it.
void ReleaseHdrTarget(DiligentBackendState& impl) noexcept;

// ─── Render graph passes (DiligentToneMapPass.cpp) ─────────────────────

/// Creates the tone map's shaders, sampler and binding layout on the
/// graphics adapter. Pipelines and the binding set come when first needed.
[[nodiscard]] bool CreateToneMapResources(DiligentBackendState& impl);

/// Destroys every tone map object on the graphics adapter.
void DestroyToneMapResources(DiligentBackendState& impl) noexcept;

/// Drops the binding set that reads the HDR scene texture. Called before
/// that texture is destroyed.
void ForgetToneMapInput(DiligentBackendState& impl) noexcept;

/// Adds tone mapping and, when the quality asks for it, SMAA to
/// `impl.frameGraph`: the HDR scene texture in, the back buffer out,
/// composited over what the back buffer holds. When SMAA cannot run this
/// frame the image is tone mapped without it. Returns false when nothing
/// could be set up.
[[nodiscard]] bool AddPostProcessPasses(DiligentBackendState& impl,
                                        const Scene::PostProcessData& post);

// ─── Render graph passes (DiligentSmaaPass.cpp) ────────────────────────

/// Format of the texture the tone map writes for SMAA: sRGB 8-bit for an
/// sRGB back buffer, half float for a float one, plain 8-bit otherwise.
[[nodiscard]] Gfx::ResourceFormat SmaaColorFormatFor(Gfx::ResourceFormat backBuffer) noexcept;

/// Makes whatever SMAA still lacks for `preset` and a back buffer of this
/// format and size, and fills `frame`. Returns false when SMAA cannot run.
[[nodiscard]] bool PrepareSmaa(DiligentBackendState& impl,
                               Quality::SmaaPreset preset,
                               Gfx::ResourceFormat backBufferFormat,
                               Gfx::GraphicsExtent extent,
                               SmaaFrame& frame);

/// Adds the three SMAA passes after a tone map pass that wrote `frame.color`.
void AddSmaaPasses(DiligentBackendState& impl, const SmaaFrame& frame);

/// Destroys every SMAA object on the graphics adapter.
void DestroySmaaResources(DiligentBackendState& impl) noexcept;

// ─── Render graph passes (DiligentShadowPass.cpp) ──────────────────────

// RenderShadowGraph is declared in DiligentScenePasses.h, next to the draw
// list it reads.

/// Drops the shadow binding sets that read `texture`. Called before that
/// texture is destroyed.
void ForgetShadowAlbedo(DiligentBackendState& impl, Gfx::TextureHandle texture) noexcept;

/// Destroys every shadow pass object on the graphics adapter.
void DestroyShadowPassResources(DiligentBackendState& impl) noexcept;

// ─── Sky environment maps (DiligentEnvironmentMap.cpp) ─────────────────

/// Makes the environment maps match this view's sky, when the view draws a
/// sky and the quality has reflections on; draws them again only after a
/// change. Leaves the context's render targets unbound. Returns whether the
/// scene reads the maps this frame.
bool PrepareEnvironment(DiligentBackendState& impl,
                        const Scene::RenderEnvironmentData& env,
                        const Scene::RenderLightingData& lighting);

/// Mip count of the specular map the scene reads this frame, 0 for none.
[[nodiscard]] float EnvironmentMipCount(const DiligentBackendState& impl) noexcept;

/// Points a scene binding's environment variables at the sky's and the
/// probe's maps, or at the black fallback for those there are none of.
void BindEnvironment(const DiligentBackendState& impl, const SceneBindingVariables& vars);

/// Cubes of `size` texels a face in `maps`, made again on a new size, and
/// the shared filter pipelines. Returns false when they cannot be made.
[[nodiscard]] bool EnsureFilteredEnvironment(DiligentBackendState& impl,
                                             FilteredEnvironment& maps,
                                             std::uint32_t size,
                                             const char* name);

/// Makes the source's mips and filters both maps from it; the source must
/// already hold its first mip on every face.
[[nodiscard]] bool FilterEnvironment(DiligentBackendState& impl, const FilteredEnvironment& maps);

/// The sky, sun and fog as the environment passes read them; the maps
/// that hold them are drawn again when this changes.
[[nodiscard]] EnvironmentConstants DescribeSky(const Scene::RenderEnvironmentData& env,
                                               const Scene::RenderLightingData& lighting);

/// Destroys the cubes of `maps` and leaves it empty.
void DestroyFilteredEnvironment(DiligentBackendState& impl, FilteredEnvironment& maps) noexcept;

/// Destroys the maps; with `everything`, the shaders and pipelines too.
void DestroyEnvironmentResources(DiligentBackendState& impl, bool everything) noexcept;

/// HLSL of the sky functions the scene and environment shaders share.
[[nodiscard]] const char* SkyFunctionsShaderSource() noexcept;

} // namespace SagaEngine::Render::Backend
