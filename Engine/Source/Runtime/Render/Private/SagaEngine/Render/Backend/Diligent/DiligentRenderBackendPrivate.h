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

/// The most levels of detail a mesh keeps, as MeshAsset holds them.
inline constexpr std::uint32_t kMeshMaxLods = 4;
static_assert(std::tuple_size_v<decltype(MeshAsset::lods)> == kMeshMaxLods);

/// The buffers of one level of detail.
struct MeshLodGPU
{
    Gfx::BufferHandle vertexBuffer;
    Gfx::BufferHandle indexBuffer;
    Diligent::Uint32  vertexCount  = 0;
    Diligent::Uint32  indexCount   = 0;
    /// Camera distance from which this level is drawn, before the
    /// quality's and the camera's scale; 0 for the first.
    float distance = 0.0f;
};

struct MeshGPU
{
    /// The first LOD's local bounds; a mesh without them is never culled.
    MeshAabb bounds{};
    bool hasBounds = false;
    Diligent::Uint32 vertexStride = 0;
    /// The levels the asset gave, finest first; at least one.
    std::array<MeshLodGPU, kMeshMaxLods> lods{};
    std::uint8_t lodCount = 0;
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

/// What the scene shaders read through a material's binding set, in slot
/// order: the material's four textures, the shadow map, the four
/// environment cubes, the ambient occlusion visibility, the contact shadow
/// visibility, the volumetric fog's grid, the local lights with their
/// clusters, the local shadow map and the irradiance volume's three
/// textures (DiligentSceneDraws.cpp names the slots).
inline constexpr std::size_t kSceneTextureCount = 19u;
using SceneTextureInputs = std::array<Gfx::TextureHandle, kSceneTextureCount>;

/// A material's binding set for one vertex shader and the textures it was
/// made with. It is made again when any of them changes.
struct SceneMaterialSet
{
    Gfx::BindingSetHandle set{};
    SceneTextureInputs inputs{};
};

struct MaterialGPU
{
    /// Binding sets for static draws, skinned draws, skinned draws that
    /// also write motion vectors and batches of static draws, made on first
    /// use.
    std::array<SceneMaterialSet, 4> sceneSets{};
    MaterialRenderQueue renderQueue = MaterialRenderQueue::Opaque;
    MaterialCullMode    cullMode   = MaterialCullMode::Back;
    OpaqueShadingModel  shadingModel = OpaqueShadingModel::Unlit;
    bool                writesDepth = true;
    bool                receivesShadows = true;
    bool                castsShadows = true;
    bool receivesDecals = true;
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
    float clearCoat = 0.0f;
    float clearCoatRoughness = 0.1f;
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

/// The directional shadow map, a Depth32Float 2D array on the graphics
/// adapter with one layer per cascade, that the shadow pass writes and the
/// scene passes sample.
struct ShadowResources
{
    Gfx::TextureHandle texture{};
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::uint32_t cascades = 0;
    std::uint32_t creationCount = 0;
    std::uint32_t recreationCount = 0;
};

/// Graphics adapter objects of the shadow pass. There are six variants:
/// static or skinned casters, each opaque or alpha tested, and static
/// casters drawn many at once, opaque or alpha tested. Everything is made
/// the first time the pass runs.
inline constexpr std::size_t kShadowVariantCount = 6u;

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
    /// The vertex and alpha shaders that read each caster's constants by
    /// its instance.
    Gfx::ShaderHandle instancedVS{};
    Gfx::ShaderHandle instancedAlphaPS{};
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

/// The GPU particles: where each slot's particle was born, in one Rgba32Float
/// texture of `capacity` slots, 256 across, split among the emitters by
/// their ids; the compute pass that updates it; and this view's draws,
/// farthest first. Made the first time a view has emitters.
/// Decals: their pictures, copied into the layers of one texture array
/// with its mips, and the view's decals of this frame, which the local
/// light pass writes into the lights' texture and sorts into the clusters.
struct DecalResources
{
    struct Picture
    {
        /// The texture it was copied from; invalid while the layer is free.
        TextureHandle source = TextureHandle::kInvalid;
        Gfx::TextureHandle copiedFrom{};
        /// What the copy read it through.
        Gfx::BindingSetHandle set{};
        std::uint64_t lastFrame = 0;
    };

    Gfx::ShaderHandle copyPS{};
    Gfx::BindingLayoutHandle copyLayout{};
    Gfx::PipelineHandle copyPipeline{};
    Gfx::SamplerHandle copySampler{};
    /// Rgba8UnormSrgb, kSceneDecalPictures layers of `size` texels square.
    Gfx::TextureHandle pictures{};
    std::uint32_t size = 0;
    std::array<Picture, kSceneDecalPictures> layers{};
    std::uint64_t frame = 0;
    bool failed = false;

    /// This frame's decals, in the view's order: each one's world to box
    /// rows and its bounding sphere, then its colour and its picture's layer
    /// (or -1), roughness, metalness and angle fade.
    std::uint32_t count = 0;
    std::array<GpuFloat4, 4u * kSceneMaxDecals> boxes{};
    std::array<GpuFloat4, 2u * kSceneMaxDecals> looks{};
};

struct ParticleResources
{
    /// An emitter's run of slots, and the frame that last drew it.
    struct Allocation
    {
        std::uint32_t first = 0;
        std::uint32_t count = 0;
        std::uint64_t lastFrame = 0;
    };

    struct Draw
    {
        GpuParticleConstants constants{};
        Gfx::TextureHandle shape{};
        float distanceSq = 0.0f;
    };

    /// A set binds the state, the shape and the fog's grid.
    struct DrawSet
    {
        Gfx::TextureHandle shape{};
        Gfx::TextureHandle fog{};
        Gfx::TextureHandle state{};
        Gfx::BindingSetHandle set{};
    };

    struct Pipeline
    {
        Gfx::ResourceFormat color = Gfx::ResourceFormat::Unknown;
        Gfx::ResourceFormat depth = Gfx::ResourceFormat::Unknown;
        bool additive = false;
        Gfx::PipelineHandle handle{};
    };

    Gfx::ShaderHandle updateCS{};
    Gfx::ShaderHandle drawVS{};
    Gfx::ShaderHandle drawPS{};
    Gfx::BindingLayoutHandle updateLayout{};
    Gfx::BindingLayoutHandle drawLayout{};
    Gfx::PipelineHandle updatePipeline{};
    Gfx::BindingSetHandle updateSet{};
    Gfx::SamplerHandle sampler{};
    Gfx::TextureHandle state{};
    std::uint32_t capacity = 0;
    std::unordered_map<std::uint64_t, Allocation> allocations;
    std::vector<Draw> draws;
    std::vector<DrawSet> sets;
    std::vector<Pipeline> pipelines;
    /// Counts the frames, so an emitter missing from two frames gives its
    /// slots back.
    std::uint64_t frame = 0;
    bool ready = false;
    bool failed = false;
};

/// Graphics adapter objects of the depth prepass. Its draws use the scene's
/// vertex shaders; the six variants are static or skinned, each opaque or
/// alpha tested, as in the shadow pass, and the opaque pass's batches of
/// static draws, opaque or alpha tested. Made the first time it runs.
inline constexpr std::size_t kDepthPrepassVariantCount = 6u;

struct DepthPrepassResources
{
    struct Pipeline
    {
        std::size_t variant = 0;
        Gfx::CullMode cullMode = Gfx::CullMode::Back;
        Gfx::PipelineHandle handle{};
    };

    struct AlbedoSet
    {
        std::size_t variant = 0;
        Gfx::TextureHandle albedo{};
        Gfx::BindingSetHandle set{};
    };

    Gfx::ShaderHandle alphaPS{};
    std::array<Gfx::BindingLayoutHandle, kDepthPrepassVariantCount> layouts{};
    std::array<Gfx::BindingSetHandle, kDepthPrepassVariantCount> plainSets{};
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

    /// What the opaque draws write for screen-space reflections, at the
    /// scene's size; made only while the quality turns them on. World
    /// normal and roughness, the share of the ambient reflection that shows
    /// (fog and occlusion included), and that reflection.
    Gfx::TextureHandle normalRoughness{};
    Gfx::TextureHandle reflectionWeight{};
    Gfx::TextureHandle ambientReflection{};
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
    Gfx::TextureHandle boundBloom{};
    Gfx::TextureHandle boundExposure{};
    Gfx::TextureHandle boundLookTable{};
    /// 1x1 black texture read in place of the bloom, and of the look table,
    /// when they do not run.
    Gfx::TextureHandle bloomFallback{};
    /// 1x1 R32Float read in place of the measured brightness when the
    /// exposure is manual; the shader ignores it then.
    Gfx::TextureHandle exposureFallback{};
};

/// Graphics adapter objects of bloom. The shaders, layouts and pipelines
/// are made the first time it runs; the levels follow the scene's size and
/// the quality's level count, and are released when the quality turns
/// bloom off.
struct BloomResources
{
    Gfx::ShaderHandle downsamplePS{};
    Gfx::ShaderHandle upsamplePS{};
    Gfx::BindingLayoutHandle downsampleLayout{};
    Gfx::BindingLayoutHandle upsampleLayout{};
    Gfx::PipelineHandle downsample{};
    Gfx::PipelineHandle upsample{};
    Gfx::SamplerHandle sampler{};
    bool sharedReady = false;
    bool sharedFailed = false;

    /// Level i is half of level i - 1, level 0 half of the scene. `down`
    /// holds each halving, `up` each level with everything below it added.
    std::vector<Gfx::TextureHandle> down;
    std::vector<Gfx::TextureHandle> up;
    std::vector<Gfx::GraphicsExtent> extents;
    std::vector<Gfx::BindingSetHandle> downsampleInputs;
    std::vector<Gfx::BindingSetHandle> upsampleInputs;
    Gfx::TextureHandle sceneColor{};
    std::uint32_t sceneWidth = 0;
    std::uint32_t sceneHeight = 0;
};

/// Graphics adapter objects of auto exposure. The shaders, layouts and
/// pipelines are made the first time it runs. The tiles follow the scene's
/// size; the brightness it adapted to is kept across frames and resizes.
struct AutoExposureResources
{
    Gfx::ShaderHandle histogramCS{};
    Gfx::ShaderHandle adaptCS{};
    Gfx::BindingLayoutHandle histogramLayout{};
    Gfx::BindingLayoutHandle adaptLayout{};
    Gfx::PipelineHandle histogram{};
    Gfx::PipelineHandle adapt{};
    bool sharedReady = false;
    bool sharedFailed = false;

    /// 1x1 R32Float holding the log2 luminance the exposure adapted to.
    /// `hasHistory` is true once a frame wrote it, so the next one eases
    /// from it instead of snapping.
    Gfx::TextureHandle adapted{};
    bool hasHistory = false;

    /// One row of 256 bins per 64 x 64 tile of the scene.
    Gfx::TextureHandle tiles{};
    std::uint32_t tilesX = 0;
    std::uint32_t tilesY = 0;
    Gfx::TextureHandle sceneColor{};
    Gfx::BindingSetHandle histogramInputs{};
    Gfx::BindingSetHandle adaptInputs{};
};

/// Graphics adapter objects of screen-space reflections. The shaders,
/// layouts and pipelines are made the first time they run; the depth
/// pyramid, the scene copy and the trace follow the scene's size.
struct ScreenSpaceReflectionResources
{
    Gfx::ShaderHandle pyramidCopyCS{};
    Gfx::ShaderHandle pyramidDownCS{};
    Gfx::ShaderHandle copyPS{};
    Gfx::ShaderHandle tracePS{};
    Gfx::ShaderHandle compositePS{};
    Gfx::BindingLayoutHandle pyramidCopyLayout{};
    Gfx::BindingLayoutHandle pyramidDownLayout{};
    Gfx::BindingLayoutHandle copyLayout{};
    Gfx::BindingLayoutHandle traceLayout{};
    Gfx::BindingLayoutHandle compositeLayout{};
    Gfx::PipelineHandle pyramidCopy{};
    Gfx::PipelineHandle pyramidDown{};
    Gfx::PipelineHandle copy{};
    Gfx::PipelineHandle trace{};
    Gfx::PipelineHandle composite{};
    Gfx::SamplerHandle sampler{};
    bool sharedReady = false;
    bool sharedFailed = false;

    /// Nearest depth in R32Float mips, the lit scene copied with its mips,
    /// and the traced reflection, premultiplied by how far it is trusted.
    Gfx::TextureHandle pyramid{};
    Gfx::TextureHandle sceneCopy{};
    Gfx::TextureHandle traced{};
    std::vector<Gfx::GraphicsExtent> pyramidExtents;
    std::uint32_t sceneMips = 0;
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::uint32_t traceWidth = 0;
    std::uint32_t traceHeight = 0;
    Gfx::TextureHandle sceneColor{};
    Gfx::BindingSetHandle pyramidCopyInputs{};
    std::vector<Gfx::BindingSetHandle> pyramidDownInputs;
    Gfx::BindingSetHandle copyInputs{};
    Gfx::BindingSetHandle traceInputs{};
    Gfx::BindingSetHandle compositeInputs{};
};

/// Local lights: the compute shader that copies them into a texture and
/// sorts them into the clusters of the view, both textures, and the lights
/// of this frame as the draws read them.
struct LocalLightResources
{
    Gfx::ShaderHandle shader{};
    Gfx::BindingLayoutHandle layout{};
    Gfx::PipelineHandle pipeline{};
    /// Three Rgba32Float texels a light, and four R32Uint words a cluster:
    /// a bit for each light that reaches it.
    Gfx::TextureHandle data{};
    Gfx::TextureHandle clusters{};
    Gfx::BindingSetHandle inputs{};
    bool ready = false;

    /// The lights of this frame, nearest to the camera first: position and
    /// range, colour times intensity and the outer cone (-2 for a point
    /// light), direction and the inner cone.
    std::uint32_t count = 0;
    std::array<GpuFloat4, 3u * kSceneMaxLocalLights> packed{};
    /// Where each of them sits in the view's own list.
    std::array<std::uint32_t, kSceneMaxLocalLights> sources{};
    /// A texel for each light's shadow (first layer of the local shadow
    /// map or -1, sides, texel size per metre away, one over the map's
    /// size) and each layer's light view-projection as four columns.
    std::array<GpuFloat4, kSceneMaxLocalLights> shadows{};
    std::array<GpuFloat4, 4u * kSceneMaxLocalShadowLayers> shadowMatrices{};
    std::uint32_t shadowLayers = 0;
};

/// Mirrors cbuffer SagaConstants0 of the depth of field compute shaders.
struct DepthOfFieldConstants
{
    GpuFloat4x4 invProj{};
    GpuFloat4 lens{};   ///< radius scale, focus distance, widest radius, scene pixels a blur pixel
    GpuFloat4 size{};   ///< blur size, scene size
    GpuFloat4 gather{}; ///< samples
};

/// Mirrors cbuffer SagaConstants0 of the motion blur compute shaders.
struct MotionBlurConstants
{
    GpuFloat4x4 invViewProj{};        ///< this frame's clip to world, as drawn
    GpuFloat4x4 unjitteredViewProj{}; ///< this frame's world to clip, without jitter
    GpuFloat4x4 prevViewProj{};       ///< last frame's world to clip, without jitter
    GpuFloat4x4 invProj{};            ///< clip to view, as drawn
    GpuFloat4 size{};                 ///< scene size, tile grid size
    GpuFloat4 blur{}; ///< pixels per UV of motion, longest radius, tile size, samples
};

/// Motion blur: four compute passes at the scene's size (each pixel's
/// blur in pixels and its view depth, the fastest blur of each tile, the
/// fastest around each tile, and the blur gathered along it) and a draw
/// that copies the result back into the scene's colour.
struct MotionBlurResources
{
    Gfx::ShaderHandle velocityCS{};
    Gfx::ShaderHandle tileCS{};
    Gfx::ShaderHandle neighbourCS{};
    Gfx::ShaderHandle gatherCS{};
    Gfx::ShaderHandle copyPS{};
    Gfx::BindingLayoutHandle velocityLayout{};
    Gfx::BindingLayoutHandle tileLayout{};
    Gfx::BindingLayoutHandle neighbourLayout{};
    Gfx::BindingLayoutHandle gatherLayout{};
    Gfx::BindingLayoutHandle copyLayout{};
    Gfx::PipelineHandle velocity{};
    Gfx::PipelineHandle tile{};
    Gfx::PipelineHandle neighbour{};
    Gfx::PipelineHandle gather{};
    Gfx::PipelineHandle copy{};
    bool sharedReady = false;
    bool sharedFailed = false;

    Gfx::TextureHandle blurVectors{}; ///< blur in pixels and view depth
    Gfx::TextureHandle tiles{};       ///< fastest blur of each tile
    Gfx::TextureHandle neighbours{};  ///< fastest blur around each tile
    Gfx::TextureHandle blurred{};     ///< the blurred scene
    Gfx::BindingSetHandle velocityInputs{};
    Gfx::BindingSetHandle tileInputs{};
    Gfx::BindingSetHandle neighbourInputs{};
    Gfx::BindingSetHandle gatherInputs{};
    Gfx::BindingSetHandle copyInputs{};
    std::uint32_t width = 0; ///< The scene's size.
    std::uint32_t height = 0;
    std::uint32_t tileSize = 0;
    std::uint32_t tilesX = 0;
    std::uint32_t tilesY = 0;
    Gfx::TextureHandle sceneColor{};
    Gfx::TextureHandle sceneDepth{};
    Gfx::TextureHandle motion{};

    /// This frame's: whether the passes run, and their constants.
    bool active = false;
    MotionBlurConstants constants{};
};

/// Depth of field: two compute passes (the scene's colour and circle of
/// confusion, then the blur gathered on a disc) at full or half size, and
/// a draw that blends the blur over the scene's colour where it is wider
/// than a pixel.
struct DepthOfFieldResources
{
    Gfx::ShaderHandle prepareCS{};
    Gfx::ShaderHandle gatherCS{};
    Gfx::ShaderHandle compositePS{};
    Gfx::BindingLayoutHandle prepareLayout{};
    Gfx::BindingLayoutHandle gatherLayout{};
    Gfx::BindingLayoutHandle compositeLayout{};
    Gfx::PipelineHandle prepare{};
    Gfx::PipelineHandle gather{};
    Gfx::PipelineHandle composite{};
    Gfx::SamplerHandle sampler{};
    bool sharedReady = false;
    bool sharedFailed = false;

    Gfx::TextureHandle input{};   ///< colour and radius
    Gfx::TextureHandle blurred{}; ///< blurred colour and the blur's radius
    Gfx::BindingSetHandle prepareInputs{};
    Gfx::BindingSetHandle gatherInputs{};
    Gfx::BindingSetHandle compositeInputs{};
    std::uint32_t width = 0; ///< Blur size.
    std::uint32_t height = 0;
    Gfx::TextureHandle sceneColor{};
    Gfx::TextureHandle sceneDepth{};

    /// This frame's: whether the pass runs, and its constants.
    bool active = false;
    DepthOfFieldConstants constants{};
};

/// What an irradiance volume's probes were drawn from: when any of it
/// changes, the probes are drawn again.
struct IrradianceVolumeKey
{
    Scene::IrradianceVolumeData volume{};
    std::array<std::uint32_t, 3> cells{};
    std::uint64_t light = 0; ///< The sky, the sun and the local lights.
    bool shadows = false;

    [[nodiscard]] bool operator==(const IrradianceVolumeKey& other) const noexcept
    {
        return volume.boxMin == other.volume.boxMin && volume.boxMax == other.volume.boxMax &&
               volume.revision == other.volume.revision && cells == other.cells &&
               light == other.light && shadows == other.shadows;
    }
};

/// The irradiance volume: the probes' small cube faces, the compute pass
/// that turns each probe's faces into first-order spherical harmonics, and
/// two sets of three volume textures (red, green, blue), one read by the
/// scene while the other is filled a few probes each frame.
struct IrradianceVolumeResources
{
    Gfx::ShaderHandle shader{};
    Gfx::BindingLayoutHandle layout{};
    Gfx::PipelineHandle pipeline{};
    bool sharedReady = false;
    bool sharedFailed = false;

    /// The faces of the probes drawn in one frame, six layers a probe, and
    /// the depth they are drawn with.
    Gfx::TextureHandle faces{};
    Gfx::TextureHandle depth{};
    std::uint32_t faceLayers = 0;

    struct Set
    {
        std::array<Gfx::TextureHandle, 3> channels{};
        Gfx::BindingSetHandle inputs{};
        std::array<std::uint32_t, 3> cells{};
    };
    std::array<Set, 2> sets{};
    /// The set the scene reads, or -1 before one was finished.
    int front = -1;
    IrradianceVolumeKey shown{};
    /// The set being filled, its key and the next probe to draw.
    bool building = false;
    IrradianceVolumeKey wanted{};
    std::uint32_t next = 0;
    bool drawnThisFrame = false;
    /// True when this frame's scene reads the front set.
    bool active = false;
};

/// The local shadow map, a Depth32Float 2D array on the graphics adapter:
/// one layer for each spot light that casts shadows and six for each such
/// point light. Only the first Submit of a frame draws it.
/// What a shadow map's layers were last drawn with, so a layer drawn just
/// as before can be kept. Each layer holds the words of its view and of
/// every caster drawn into it; an empty one is drawn again.
struct ShadowLayerCache
{
    Gfx::TextureHandle map{};
    std::vector<std::vector<std::uint32_t>> layers;
};

struct LocalShadowResources
{
    Gfx::TextureHandle texture{};
    std::uint32_t size = 0;
    std::uint32_t layers = 0;
    /// This frame's layers: the light's view-projection of each, as handed
    /// out by PrepareLocalShadows.
    std::array<::SagaEngine::Math::Mat4, kSceneMaxLocalShadowLayers> viewProj{};
    /// The share of each layer's side its light draws into this frame.
    std::array<float, kSceneMaxLocalShadowLayers> scale{};
    /// The light that each layer was last given to, as one past its place
    /// in the view's local lights (0 when none), and how many layers it took
    /// from there. A light keeps its layers from frame to frame where it can.
    std::array<std::uint32_t, kSceneMaxLocalShadowLayers> owner{};
    std::array<std::uint32_t, kSceneMaxLocalShadowLayers> ownerSides{};
    /// Bit i: layer i is given out this frame.
    std::uint64_t layersThisFrame = 0u;
    ShadowLayerCache cache{};
    bool drawnThisFrame = false;
};

/// Contact shadows: the compute shader that walks each pixel towards the
/// sun through the scene's depth, and what it writes.
struct ContactShadowResources
{
    Gfx::ShaderHandle shader{};
    Gfx::BindingLayoutHandle layout{};
    Gfx::PipelineHandle pipeline{};
    bool sharedReady = false;
    bool sharedFailed = false;

    /// The sun's visibility from 0 to 1 at the trace size, and the set that
    /// reads `sceneDepth` into it.
    Gfx::TextureHandle visibility{};
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    Gfx::TextureHandle sceneDepth{};
    Gfx::BindingSetHandle inputs{};
};

/// What one frame's contact shadow pass uses, filled by
/// PrepareContactShadows.
struct ContactShadowFrame
{
    bool active = false;
    Gfx::GraphicsExtent extent{};
    float scale = 0.0f; ///< Of the scene's size, as the opaque draws read it.
    std::uint32_t steps = 0;
    GpuFloat4 towardsSun{}; ///< Unit direction to the sun in view space.
};

/// Volumetric fog: the compute shaders that light the cells of a grid
/// following the view and gather them along each column, and the grids.
struct VolumetricFogResources
{
    Gfx::ShaderHandle injectCS{};
    Gfx::ShaderHandle integrateCS{};
    Gfx::BindingLayoutHandle injectLayout{};
    Gfx::BindingLayoutHandle integrateLayout{};
    Gfx::PipelineHandle inject{};
    Gfx::PipelineHandle integrate{};
    bool sharedReady = false;
    bool sharedFailed = false;

    /// Each cell's light and extinction, and the light gathered with the
    /// transmittance up to each slice, both Rgba16Float volumes; the sets
    /// read `shadowMap` and the cells.
    Gfx::TextureHandle cells{};
    Gfx::TextureHandle integrated{};
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::uint32_t slices = 0;
    Gfx::TextureHandle shadowMap{};
    Gfx::BindingSetHandle injectInputs{};
    Gfx::BindingSetHandle integrateInputs{};
};

/// What one frame's volumetric fog uses, filled by PrepareVolumetricFog.
struct VolumetricFogFrame
{
    bool active = false;
    std::array<std::uint32_t, 3> cells{}; ///< Across, up and into the view.
    float range = 0.0f;                   ///< Metres of view depth the grid reaches.
    GpuFloat4 grid{};                     ///< xyz cells, w range.
    GpuFloat4 light{};                    ///< x anisotropy, y the sun's share.
};

/// Where a drawn entity was last frame, for its motion vectors.
struct EntityMotionHistory
{
    ::SagaEngine::Math::Mat4 model = ::SagaEngine::Math::Mat4::Identity();
    std::vector<float> bones; ///< Sixteen floats a bone, as DrawItem's.
};

/// Temporal anti-aliasing: the motion vectors the opaque draws write, the
/// history it blends into, and where the camera and each entity were the
/// frame before.
struct TemporalAAResources
{
    Gfx::ShaderHandle resolveCS{};
    Gfx::ShaderHandle sharpenPS{};
    Gfx::BindingLayoutHandle resolveLayout{};
    Gfx::BindingLayoutHandle sharpenLayout{};
    Gfx::PipelineHandle resolve{};
    Gfx::PipelineHandle sharpen{};
    Gfx::SamplerHandle sampler{};
    bool sharedReady = false;
    bool sharedFailed = false;

    /// At the scene's size: the motion of each pixel since the last frame
    /// in UV (Rgba16Float, as the other opaque targets; z is 1 where a draw
    /// wrote it, w its view depth last frame) and two histories, colour with
    /// coverage and view depth, that take turns being read and written.
    Gfx::TextureHandle velocity{};
    std::array<Gfx::TextureHandle, 2> history{};
    std::array<Gfx::TextureHandle, 2> historyDepth{};
    std::array<Gfx::BindingSetHandle, 2> resolveInputs{};
    std::array<Gfx::BindingSetHandle, 2> sharpenInputs{};
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    Gfx::TextureHandle sceneColor{};
    Gfx::TextureHandle sceneDepth{};

    /// The history written last, whether it holds a frame yet, and the next
    /// sample of the camera's jitter.
    std::uint32_t current = 0;
    bool historyValid = false;
    std::uint32_t jitterIndex = 0;
    /// Only the first Submit of a frame is anti-aliased; set when the
    /// resolve ran.
    bool usedThisFrame = false;
    bool resolved = false;
    /// Frames since the history started, for GTAO's noise.
    std::uint32_t frames = 0;
    /// The camera's unjittered view-projection last frame, and each entity.
    ::SagaEngine::Math::Mat4 previousViewProj = ::SagaEngine::Math::Mat4::Identity();
    bool previousViewProjValid = false;
    std::unordered_map<std::uint64_t, EntityMotionHistory> entities;
};

/// What one frame's temporal anti-aliasing uses, filled by
/// PrepareTemporalAA.
struct TemporalAAFrame
{
    bool active = false;
    /// The jitter added to the camera this frame, in pixels.
    float jitterX = 0.0f;
    float jitterY = 0.0f;
    /// This frame's view-projection without the jitter and the inverse of
    /// the jittered one, and last frame's without its jitter.
    ::SagaEngine::Math::Mat4 unjitteredViewProj = ::SagaEngine::Math::Mat4::Identity();
    ::SagaEngine::Math::Mat4 invViewProj = ::SagaEngine::Math::Mat4::Identity();
    ::SagaEngine::Math::Mat4 previousViewProj = ::SagaEngine::Math::Mat4::Identity();
    bool historyValid = false;
    /// False when only the motion vectors are written, for motion blur,
    /// without the jitter, the history or the resolve.
    bool resolve = false;
    std::uint32_t write = 0; ///< The history written this frame.
    /// GTAO varies its noise by this frame index (0 to 63).
    std::uint32_t noiseIndex = 0;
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
    std::uint32_t size = 0;
    std::uint32_t specularMips = 0;
};

/// The reflection probe's maps, the depth target it is drawn with, and
/// what it was last drawn from.
struct ReflectionProbeResources
{
    FilteredEnvironment maps{};
    Gfx::TextureHandle depth{};
    std::uint32_t depthSize = 0;

    /// What the probe sees, kept until the view gives a new list.
    std::vector<Scene::DrawItem> items;
    /// The surfaces those items point to.
    std::vector<Scene::SurfaceOverride> surfaces;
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
    bool fallbackCleared = false;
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

/// Graphics adapter objects of GTAO ambient occlusion, from the upstream
/// XeGTAO shader under Vendor/XeGTAO (MIT). The shaders and layouts are made
/// the first time it runs, the textures follow the scene size, and all of it
/// is released when the quality turns ambient occlusion off. The 1x1
/// fallback, which holds full visibility, stays with the scene draws.
inline constexpr std::size_t kAmbientOcclusionLevelCount = 4u;

struct AmbientOcclusionResources
{
    Gfx::ShaderHandle prefilterCS{};
    Gfx::ShaderHandle denoiseCS{};
    Gfx::ShaderHandle denoiseLastCS{};
    std::array<Gfx::ShaderHandle, kAmbientOcclusionLevelCount> mainCS{};
    Gfx::PipelineHandle prefilter{};
    Gfx::PipelineHandle denoise{};
    Gfx::PipelineHandle denoiseLast{};
    std::array<Gfx::PipelineHandle, kAmbientOcclusionLevelCount> main{};
    std::array<bool, kAmbientOcclusionLevelCount> mainFailed{};
    Gfx::BindingLayoutHandle prefilterLayout{};
    Gfx::BindingLayoutHandle mainLayout{};
    Gfx::BindingLayoutHandle denoiseLayout{};
    Gfx::SamplerHandle pointSampler{};
    bool sharedReady = false;
    bool sharedFailed = false;

    /// View-space depth with its mips, the raw occlusion term and its depth
    /// edges, a second term for blurs past the first, and the visibility the
    /// scene reads. All at the size GTAO searches at.
    Gfx::TextureHandle depthMips{};
    Gfx::TextureHandle term{};
    Gfx::TextureHandle edges{};
    Gfx::TextureHandle scratch{};
    Gfx::TextureHandle visibility{};
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::uint32_t denoisePasses = 0;
    /// The scene depth the prefilter's set reads.
    Gfx::TextureHandle sceneDepth{};
    Gfx::BindingSetHandle prefilterInputs{};
    Gfx::BindingSetHandle mainInputs{};
    /// One set per blur, in the order they run.
    std::vector<Gfx::BindingSetHandle> denoiseInputs;
};

/// What one frame's GTAO passes use, filled by PrepareAmbientOcclusion.
struct AmbientOcclusionFrame
{
    bool active = false;
    Gfx::PipelineHandle main{};
    Gfx::GraphicsExtent extent{}; ///< Size GTAO searches at.
    float scale = 0.0f;           ///< That size over the scene's.
    Quality::AmbientOcclusionQuality quality{};
    /// XeGTAO's noise index: the frame under temporal anti-aliasing, so
    /// the noise moves and averages out, and 0 otherwise.
    std::uint32_t noiseIndex = 0;
};

/// Graphics adapter objects of the scene passes: opaque, transparent and sky
/// draws into the scene target, the probe's faces or the back buffer.
/// The shaders, layouts and samplers are made when the backend starts; the
/// pipelines on first use for each state and target format.
struct SceneDrawResources
{
    struct PipelineKey
    {
        bool sky = false;
        bool skinned = false;
        bool transparent = false;
        bool writesDepth = true;
        bool depthPrepassed = false;
        /// Writes the four targets of SceneTarget::reflectionInputs.
        bool reflectionInputs = false;
        /// Also writes the motion vectors, after any reflection inputs.
        bool motionVectors = false;
        /// Draws a batch of static draws at once.
        bool instanced = false;
        Gfx::CullMode cullMode = Gfx::CullMode::Back;
        Gfx::ResourceFormat colorFormat = Gfx::ResourceFormat::Unknown;
        Gfx::ResourceFormat depthFormat = Gfx::ResourceFormat::Unknown;

        bool operator==(const PipelineKey&) const = default;
    };

    struct Pipeline
    {
        PipelineKey key{};
        Gfx::PipelineHandle handle{};
    };

    Gfx::ShaderHandle staticVS{};
    Gfx::ShaderHandle skinnedVS{};
    /// The static vertex shaders that draw a batch at once, without and
    /// with motion vectors; made the first time a pipeline needs them.
    std::array<Gfx::ShaderHandle, 2> instancedVS{};
    Gfx::ShaderHandle scenePS{};
    /// The scene pixel shader that also writes the reflection inputs; made
    /// the first time an opaque pipeline needs it.
    Gfx::ShaderHandle sceneReflectionInputsPS{};
    /// The static and skinned vertex shaders that also pass on where the
    /// vertex was the frame before, and the pixel shaders, without and with
    /// the reflection inputs, that write the motion vectors; made the first
    /// time an opaque pipeline needs them.
    std::array<Gfx::ShaderHandle, 2> motionVS{};
    std::array<Gfx::ShaderHandle, 2> motionPS{};
    Gfx::ShaderHandle fullscreenVS{};
    Gfx::ShaderHandle skyPS{};
    /// Static and skinned scene layouts; only the skinned ones have bones.
    /// The third is the skinned one with last frame's bones as well, for
    /// motion vectors; the fourth is the static one with a batch's
    /// instances.
    std::array<Gfx::BindingLayoutHandle, 4> layouts{};
    Gfx::BindingLayoutHandle skyLayout{};
    Gfx::BindingSetHandle skySet{};
    Gfx::SamplerHandle materialSampler{};
    Gfx::SamplerHandle shadowSampler{};
    Gfx::SamplerHandle environmentSampler{};
    /// 1x1 depth array of one layer, bound in place of the shadow map when
    /// there is none and cleared to the far plane the first frame it is
    /// bound. Draws sample shadows only from a real map.
    Gfx::TextureHandle shadowFallback{};
    bool shadowFallbackCleared = false;
    /// 1x1 R8Uint holding 255, bound in place of the ambient occlusion
    /// visibility when GTAO does not run.
    Gfx::TextureHandle ambientOcclusionFallback{};
    /// 1x1 R8Unorm holding 1, bound in place of the contact shadow
    /// visibility when contact shadows do not run.
    Gfx::TextureHandle contactShadowFallback{};
    /// 1x1x1 volume bound in place of the volumetric fog's grid when the fog
    /// does not run; nothing reads it then.
    Gfx::TextureHandle volumetricFogFallback{};
    /// One layer, bound where a draw reads decal pictures and there are
    /// none; no decal reads it then.
    Gfx::TextureHandle decalFallback{};
    /// The grid the sky's set binds.
    Gfx::TextureHandle skyFogVolume{};
    std::vector<Pipeline> pipelines;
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
    BloomResources bloom{};
    AutoExposureResources autoExposure{};
    ScreenSpaceReflectionResources screenSpaceReflections{};
    AmbientOcclusionResources ambientOcclusion{};
    ContactShadowResources contactShadows{};
    LocalLightResources localLights{};
    LocalShadowResources localShadows{};
    ParticleResources particles{};
    DecalResources decals{};
    IrradianceVolumeResources irradiance{};
    DepthOfFieldResources depthOfField{};
    MotionBlurResources motionBlur{};
    VolumetricFogResources volumetricFog{};
    TemporalAAResources temporalAA{};
    EnvironmentResources environment{};
    DebugDrawPass debugPass;

    SceneDrawResources sceneDraws{};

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
    DepthPrepassResources     depthPrepass{};
    HdrSceneTarget            hdrTarget{};
};

struct DiligentRenderBackend::Impl : DiligentBackendState
{
};

// ─── Shared helpers (DiligentSceneShaders.cpp) ─────────────────────────

/// Compiles the scene and sky shaders on the graphics adapter into
/// `impl.sceneDraws`. Returns false and logs each shader that fails.
[[nodiscard]] bool CreateSceneShaders(DiligentBackendState& impl);

/// Compiles the scene pixel shader that also writes the reflection inputs.
[[nodiscard]] Gfx::ShaderHandle CreateSceneReflectionInputsShader(DiligentBackendState& impl);

/// A scene shader that also handles motion vectors: for the vertex stage,
/// the skinned one when `variant` is set; for the fragment stage, the one
/// that also writes the reflection inputs when it is set.
[[nodiscard]] Gfx::ShaderHandle CreateSceneMotionShader(DiligentBackendState& impl,
                                                        Gfx::ShaderStage stage,
                                                        bool variant);

/// The static scene vertex shader that draws a batch at once, with or
/// without motion vectors (DiligentSceneConstants.h has the batch).
[[nodiscard]] Gfx::ShaderHandle CreateSceneInstancedShader(DiligentBackendState& impl,
                                                           bool motionVectors);

/// HLSL of the fullscreen triangle and of the tone map, for the shaders the
/// graphics adapter compiles.
[[nodiscard]] const char* FullscreenVertexShaderSource() noexcept;
[[nodiscard]] const char* ToneMapPixelShaderSource() noexcept;

// ─── Shared helpers (DiligentRenderBackendResources.cpp) ───────────────

/// Makes the directional shadow map `resolution` texels square with a layer
/// for each of `cascades`, replacing one of another shape.
[[nodiscard]] bool EnsureShadowMap(DiligentBackendState& impl,
                                   std::uint32_t resolution,
                                   std::uint32_t cascades);

/// Destroys the shadow map on the graphics adapter and forgets its counts.
void DestroyShadowMap(DiligentBackendState& impl) noexcept;

/// Destroys the HDR scene target on the graphics adapter, and the tone map
/// binding set that reads it.
void ReleaseHdrTarget(DiligentBackendState& impl) noexcept;

/// Makes the reflection inputs of the HDR scene target at its size, when
/// they are missing. Returns false when they could not be made.
[[nodiscard]] bool EnsureReflectionInputs(DiligentBackendState& impl);

/// Destroys the reflection inputs of the HDR scene target.
void ReleaseReflectionInputs(DiligentBackendState& impl) noexcept;

// ─── Render graph passes (DiligentToneMapPass.cpp) ─────────────────────

/// Creates the tone map's shaders, sampler and binding layout on the
/// graphics adapter. Pipelines and the binding set come when first needed.
[[nodiscard]] bool CreateToneMapResources(DiligentBackendState& impl);

/// Adds a fragment texture at `slot` and its sampler at `slot + 1`, with
/// the stable ids `slot + 1` and `slot + 2`, read once per pass. The
/// fullscreen passes share it.
void AddFragmentTextureSlot(Gfx::GraphicsBindingLayoutDesc& layout, std::uint32_t slot);

/// Binds `texture` and `sampler` to the slots `AddFragmentTextureSlot` made.
void AddFragmentTextureRefs(Gfx::GraphicsBindingSetDesc& desc,
                            std::uint32_t slot,
                            Gfx::TextureHandle texture,
                            Gfx::SamplerHandle sampler);

/// Destroys every tone map object on the graphics adapter.
void DestroyToneMapResources(DiligentBackendState& impl) noexcept;

/// Drops the binding set that reads the HDR scene texture. Called before
/// that texture is destroyed.
void ForgetToneMapInput(DiligentBackendState& impl) noexcept;

/// Adds bloom and auto exposure when `post` asks for them, tone mapping
/// and, when the quality asks for it, SMAA to `impl.frameGraph`: the HDR
/// scene texture in, the back buffer out, composited over what the back
/// buffer holds. When SMAA cannot run this frame the image is tone mapped
/// without it. `frameSeconds` eases auto exposure. Returns false when
/// nothing could be set up.
[[nodiscard]] bool AddPostProcessPasses(DiligentBackendState& impl,
                                        const Scene::PostProcessData& post,
                                        float frameSeconds);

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

// ─── Render graph passes (DiligentBloomPass.cpp) ───────────────────────

/// Adds the bloom pass to `impl.frameGraph`, reading the HDR scene, when
/// the quality and `post` ask for it. Returns the texture the tone map
/// mixes in and the number of levels summed into it, or an invalid texture
/// when bloom does not run this frame.
struct BloomFrame
{
    Gfx::TextureHandle texture{};
    std::uint32_t levels = 0;
};
[[nodiscard]] BloomFrame AddBloomPass(DiligentBackendState& impl,
                                      const Scene::PostProcessData& post);

/// Destroys bloom's levels and the sets that read them or the scene; with
/// `everything`, the shaders, layouts and pipelines too.
void DestroyBloomResources(DiligentBackendState& impl, bool everything) noexcept;

// ─── Render graph passes (DiligentAutoExposurePass.cpp) ───────────────

/// Adds the auto exposure pass to `impl.frameGraph`, reading the HDR scene,
/// when `post` asks for it. It eases the stored brightness by
/// `frameSeconds`, or sets it at once with 0 or on the first frame. Returns
/// the 1x1 texture the tone map reads, or an invalid one when the exposure
/// is manual this frame.
[[nodiscard]] Gfx::TextureHandle AddAutoExposurePass(DiligentBackendState& impl,
                                                     const Scene::PostProcessData& post,
                                                     float frameSeconds);

/// Destroys the tiles and the sets that read them or the scene; with
/// `everything`, the shaders, layouts, pipelines and the stored brightness
/// too.
void DestroyAutoExposureResources(DiligentBackendState& impl, bool everything) noexcept;

// ─── Render graph passes (DiligentScreenSpaceReflectionPass.cpp) ───────

/// The scene graph's resources the reflections read and write.
struct ScreenSpaceReflectionInputs
{
    RG::RGResourceId color{};
    RG::RGResourceId depth{};
    RG::RGResourceId normalRoughness{};
    RG::RGResourceId reflectionWeight{};
    RG::RGResourceId ambientReflection{};
};

/// Adds the screen-space reflection pass to `impl.frameGraph` after the
/// sky, when the quality turns them on and the opaque draws wrote their
/// inputs: depth pyramid, scene copy, trace and composite. Returns false
/// when nothing was added.
[[nodiscard]] bool AddScreenSpaceReflectionPass(DiligentBackendState& impl,
                                                const Scene::Camera& camera,
                                                const ScreenSpaceReflectionInputs& inputs);

/// Destroys the pyramid, the scene copy, the trace and their sets; with
/// `everything`, the shaders, layouts, pipelines and sampler too.
void DestroyScreenSpaceReflectionResources(DiligentBackendState& impl, bool everything) noexcept;

// ─── Render graph passes (DiligentAmbientOcclusionPass.cpp) ────────────

/// Makes whatever GTAO still lacks for `quality` and a scene of this size,
/// and fills `frame`. Returns false, with `frame` inactive, when ambient
/// occlusion is off or cannot run.
[[nodiscard]] bool PrepareAmbientOcclusion(DiligentBackendState& impl,
                                           const Quality::AmbientOcclusionQuality& quality,
                                           Gfx::GraphicsExtent sceneExtent,
                                           AmbientOcclusionFrame& frame);

/// Adds the GTAO pass to `impl.frameGraph`: the scene depth in, the
/// visibility the opaque draws read out. `projection` is the camera's.
void AddAmbientOcclusionPass(DiligentBackendState& impl,
                             const AmbientOcclusionFrame& frame,
                             RG::RGResourceId sceneDepth,
                             const ::SagaEngine::Math::Mat4& projection);

/// The visibility the scene draws bind: GTAO's while it has one, otherwise
/// the fallback. Draws read it only when the frame constants say GTAO ran.
[[nodiscard]] Gfx::TextureHandle AmbientOcclusionInput(const DiligentBackendState& impl) noexcept;

/// Destroys GTAO's textures and the binding sets that read them or the
/// scene depth; with `everything`, the shaders, layouts and pipelines too.
/// The fallback stays with the scene draws.
void DestroyAmbientOcclusionResources(DiligentBackendState& impl, bool everything) noexcept;

// ─── Render graph passes (DiligentContactShadowPass.cpp) ───────────────

/// Makes whatever contact shadows still lack for `quality` and the scene's
/// size, and fills `frame` with the sun's direction from `lightDirection`,
/// the way its light travels. Returns false, with `frame` inactive, when
/// they are off or cannot run.
[[nodiscard]] bool PrepareContactShadows(DiligentBackendState& impl,
                                         const Quality::ContactShadowQuality& quality,
                                         const Scene::Camera& camera,
                                         const ::SagaEngine::Math::Vec3& lightDirection,
                                         ContactShadowFrame& frame);

/// Adds the contact shadow pass to `impl.frameGraph`: the scene depth in,
/// the visibility the opaque draws read out.
void AddContactShadowPass(DiligentBackendState& impl,
                          const ContactShadowFrame& frame,
                          RG::RGResourceId sceneDepth,
                          const Scene::Camera& camera);

/// The visibility the scene draws bind: the trace's while it has one,
/// otherwise the fallback. Draws read it only when the frame constants say
/// contact shadows ran.
[[nodiscard]] Gfx::TextureHandle ContactShadowInput(const DiligentBackendState& impl) noexcept;

/// Destroys the visibility and its set; with `everything`, the shader,
/// layout and pipeline too. The fallback stays with the scene draws.
void DestroyContactShadowResources(DiligentBackendState& impl, bool everything) noexcept;

// ─── Local lights (DiligentLocalLightPass.cpp) ─────────────────────────

/// Makes the local light pass and its textures. Returns false when it
/// cannot run; the draws then see no local lights.
[[nodiscard]] bool CreateLocalLightResources(DiligentBackendState& impl);

/// Picks this frame's local lights, the nearest to `cameraPosition` when
/// there are too many, into `impl.localLights`, and counts them in the
/// diagnostics.
void PrepareLocalLights(DiligentBackendState& impl,
                        const Scene::RenderLightingData& lighting,
                        const ::SagaEngine::Math::Vec3& cameraPosition);

/// Copies the lights into their texture and sorts them into the clusters
/// of `camera`'s view, drawn into a target of `width` by `height`, as a
/// render graph of its own. Fills `grid` and `depth` with what the draws
/// need to find a pixel's cluster; both stay zero, and the draws go
/// through every light, when the clusters could not be made.
void RenderLocalLightGraph(DiligentBackendState& impl,
                           const Scene::Camera& camera,
                           std::uint32_t width,
                           std::uint32_t height,
                           GpuFloat4& grid,
                           GpuFloat4& depth);

/// The two textures the draws read, or invalid ones when the pass could
/// not be made.
[[nodiscard]] Gfx::TextureHandle LocalLightDataInput(const DiligentBackendState& impl) noexcept;
[[nodiscard]] Gfx::TextureHandle LocalLightClusterInput(const DiligentBackendState& impl) noexcept;

/// Destroys every local light object on the graphics adapter.
void DestroyLocalLightResources(DiligentBackendState& impl) noexcept;

// ─── Local shadows (DiligentLocalShadowPass.cpp) ───────────────────────
// PrepareLocalShadows and RenderLocalShadowGraph are declared in
// DiligentScenePasses.h, next to the draw list they read.

/// The local shadow map the draws sample, or invalid when there is none yet.
[[nodiscard]] Gfx::TextureHandle LocalShadowInput(const DiligentBackendState& impl) noexcept;

/// Destroys the local shadow map.
void DestroyLocalShadowMap(DiligentBackendState& impl) noexcept;

/// Drops the particle sets that read `texture`, before it is destroyed
/// (DiligentParticlePass.cpp).
void ForgetParticleTexture(DiligentBackendState& impl, Gfx::TextureHandle texture) noexcept;

/// Frees the particles' shaders, pipelines, sets and state.
void DestroyParticleResources(DiligentBackendState& impl) noexcept;

/// Forgets the decal pictures copied from `texture`, which is going away.
void ForgetDecalTexture(DiligentBackendState& impl, TextureHandle texture) noexcept;

/// Frees the decal pictures and the pipeline that copies them.
void DestroyDecalResources(DiligentBackendState& impl) noexcept;

/// The decal pictures, or the white fallback while there are none.
[[nodiscard]] Gfx::TextureHandle DecalPictureInput(const DiligentBackendState& impl) noexcept;

// ─── Depth of field (DiligentDepthOfFieldPass.cpp) ──────────────────────

/// Sets this frame's depth of field from the view's lens and the quality,
/// for `camera` as drawn into the HDR target. Leaves it off without a
/// perspective camera, a tone mapper or the quality's depth of field.
void PrepareDepthOfField(DiligentBackendState& impl,
                         const Quality::DepthOfFieldQuality& quality,
                         const Scene::DepthOfFieldData& lens,
                         const Scene::Camera& camera);

/// Adds the depth of field passes to the frame graph before bloom, when
/// PrepareDepthOfField turned them on: they read the HDR colour and depth
/// and blend the blur back into the colour.
void AddDepthOfFieldPasses(DiligentBackendState& impl);

/// Destroys the targets and their sets; with `everything`, the shaders,
/// layouts and pipelines too.
void DestroyDepthOfFieldResources(DiligentBackendState& impl, bool everything) noexcept;

// ─── Motion blur (DiligentMotionBlurPass.cpp) ───────────────────────────

/// Whether this frame needs the motion vectors for motion blur: the
/// quality and the view ask for it with a shutter that is open.
[[nodiscard]] bool WantsMotionBlur(const Quality::MotionBlurQuality& quality,
                                   const Scene::MotionBlurData& shutter) noexcept;

/// Sets this frame's motion blur from the view's shutter and the quality,
/// for `camera` as drawn into the HDR target, reading the motion vectors
/// that `motion` says were written. Leaves it off without them.
void PrepareMotionBlur(DiligentBackendState& impl,
                       const Quality::MotionBlurQuality& quality,
                       const Scene::MotionBlurData& shutter,
                       const Scene::Camera& camera,
                       const TemporalAAFrame& motion);

/// Adds the motion blur passes to the frame graph after depth of field and
/// before bloom, when PrepareMotionBlur turned them on: they read the HDR
/// colour, its depth and the motion vectors and copy the blurred scene back
/// into the colour.
void AddMotionBlurPasses(DiligentBackendState& impl);

/// Destroys the targets and their sets; with `everything`, the shaders,
/// layouts and pipelines too.
void DestroyMotionBlurResources(DiligentBackendState& impl, bool everything) noexcept;

// ─── Irradiance volume (DiligentIrradianceVolume.cpp) ──────────────────
// PrepareIrradianceVolume is declared in DiligentIrradianceVolume.h.

/// The three volume textures the draws read: the front set when the scene
/// reads it this frame, otherwise fallbacks the shaders leave alone.
[[nodiscard]] std::array<Gfx::TextureHandle, 3> IrradianceVolumeInputs(
    const DiligentBackendState& impl) noexcept;

/// Destroys the volume's textures; with `everything`, its pass too.
void DestroyIrradianceVolume(DiligentBackendState& impl, bool everything) noexcept;

// ─── Render graph passes (DiligentTemporalAAPass.cpp) ──────────────────

/// Makes whatever temporal anti-aliasing still lacks for the scene's size
/// and, when the quality asks for it, fills `frame` and shifts `camera`'s
/// projection by this frame's jitter. Without it but with `motion`, only
/// the motion vectors are written, for motion blur: `frame` is active
/// without a jitter or a resolve. Returns false, with `frame` inactive and
/// `camera` as it was, when neither runs; the history then starts afresh
/// the next time it does.
[[nodiscard]] bool PrepareTemporalAA(DiligentBackendState& impl,
                                     const Quality::AntiAliasingQuality& quality,
                                     bool motion,
                                     Scene::Camera& camera,
                                     TemporalAAFrame& frame);

/// Drops temporal anti-aliasing's history and where each entity was, as
/// after a camera cut; the next frame starts them afresh.
void ForgetTemporalAAHistory(DiligentBackendState& impl) noexcept;

/// Where `entity` was drawn last frame, or nullptr when it was not.
[[nodiscard]] const EntityMotionHistory* PreviousMotion(const DiligentBackendState& impl,
                                                        std::uint64_t entity) noexcept;

/// Adds the resolve, which blends the scene into the history along the
/// motion vectors, and the pass that sharpens the result back into the
/// scene colour, after the transparent draws.
void AddTemporalAAPasses(DiligentBackendState& impl,
                         const TemporalAAFrame& frame,
                         RG::RGResourceId color,
                         RG::RGResourceId depth,
                         RG::RGResourceId velocity);

/// Remembers where the camera and every drawn entity were this frame, and
/// forgets the entities that were not drawn.
void FinishTemporalAAFrame(DiligentBackendState& impl,
                           const TemporalAAFrame& frame,
                           const std::vector<const Scene::DrawItem*>& drawn);

/// Destroys the velocity, the histories and their sets and forgets the
/// motion; with `everything`, the shaders, layouts, pipelines and sampler
/// too.
void DestroyTemporalAAResources(DiligentBackendState& impl, bool everything) noexcept;

// ─── Render graph passes (DiligentVolumetricFogPass.cpp) ───────────────

/// Makes whatever volumetric fog still lacks for `quality`, reading the
/// shadow map as it stands, and fills `frame` from `fogData`; `sun` says
/// whether a directional light shines. Returns false, with `frame`
/// inactive, when the fog is off or cannot run.
[[nodiscard]] bool PrepareVolumetricFog(DiligentBackendState& impl,
                                        const Quality::VolumetricFogQuality& quality,
                                        const Scene::FogData& fogData,
                                        bool sun,
                                        VolumetricFogFrame& frame);

/// Adds the volumetric fog pass to `impl.frameGraph`, lit with
/// `frameConstants`, and returns the gathered grid the scene and the sky
/// read.
[[nodiscard]] RG::RGResourceId AddVolumetricFogPass(DiligentBackendState& impl,
                                                    const VolumetricFogFrame& frame,
                                                    const GpuFrameConstants& frameConstants);

/// The grid the scene draws and the sky bind: the gathered one while the
/// fog has one, otherwise the fallback. They read it only when the frame
/// constants say the fog ran.
[[nodiscard]] Gfx::TextureHandle VolumetricFogInput(const DiligentBackendState& impl) noexcept;

/// Destroys the grids and their sets; with `everything`, the shaders,
/// layouts and pipelines too. The fallback stays with the scene draws.
void DestroyVolumetricFogResources(DiligentBackendState& impl, bool everything) noexcept;

// ─── Render graph passes (DiligentShadowPass.cpp) ──────────────────────

// RenderShadowGraph is declared in DiligentScenePasses.h, next to the draw
// list it reads.

/// Drops the shadow binding sets that read `texture`. Called before that
/// texture is destroyed.
void ForgetShadowAlbedo(DiligentBackendState& impl, Gfx::TextureHandle texture) noexcept;

/// Drops the depth prepass sets that read `texture`, as for the shadow pass.
void ForgetDepthPrepassAlbedo(DiligentBackendState& impl, Gfx::TextureHandle texture) noexcept;

/// Destroys every depth prepass object on the graphics adapter.
void DestroyDepthPrepassResources(DiligentBackendState& impl) noexcept;

/// Destroys every shadow pass object on the graphics adapter.
void DestroyShadowPassResources(DiligentBackendState& impl) noexcept;

// ─── Scene draws (DiligentSceneDraws.cpp) ──────────────────────────────

// The recording functions are declared in DiligentScenePasses.h, next to the
// draw list they read.

/// Creates the scene's shaders, layouts, samplers and the shadow fallback on
/// the graphics adapter. Pipelines and binding sets come when first needed.
[[nodiscard]] bool CreateSceneDrawResources(DiligentBackendState& impl);

/// Destroys the binding sets of `material`. Called before it is forgotten.
void ForgetSceneMaterial(DiligentBackendState& impl, MaterialGPU& material) noexcept;

/// Destroys every scene draw object on the graphics adapter, the binding
/// sets of every material included.
void DestroySceneDrawResources(DiligentBackendState& impl) noexcept;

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

/// The cubes the scene reads this frame, in slot order: the sky's specular
/// and irradiance maps, then the probe's, each the black fallback when
/// there is none. Invalid when not even the fallback exists.
[[nodiscard]] std::array<Gfx::TextureHandle, 4> EnvironmentTextures(
    const DiligentBackendState& impl) noexcept;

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

/// HLSL every scene shader starts with: the sky functions, the constants and
/// the vertex and pixel inputs (DiligentSceneShaders.cpp).
[[nodiscard]] std::string SceneCommonShaderSource();

/// HLSL of the volumetric fog's reads for a shader that binds the fog's grid
/// at texture `slot` with its sampler in the next one: ApplyFog and
/// FogVisibility (DiligentSceneShaders.cpp).
[[nodiscard]] std::string SceneFogShaderSource(std::uint32_t slot);

} // namespace SagaEngine::Render::Backend
