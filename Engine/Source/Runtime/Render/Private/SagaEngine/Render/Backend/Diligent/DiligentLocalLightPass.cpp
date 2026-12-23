// SPDX-License-Identifier: MPL-2.0
/// @file DiligentLocalLightPass.cpp
/// @brief Clustered local lights: each frame the lights go into a texture
///        and one compute pass sorts them into the clusters of the view, a
///        grid of tiles across the screen and slices along its depth. Each
///        pixel then lights itself with the lights of its cluster alone.

#include "SagaEngine/Core/Profiling/ProfilerMacros.h"
#include "SagaEngine/Render/Backend/Diligent/DiligentRenderBackendPrivate.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <memory>
#include <string>
#include <vector>

#include "DiligentLocalLightShaders.inl"

namespace SagaEngine::Render::Backend
{

namespace
{

constexpr std::uint32_t kConstantsSlot = 0u;
constexpr std::uint32_t kDataSlot = 1u;
constexpr std::uint32_t kClustersSlot = 2u;
constexpr std::uint32_t kShadowConstantsSlot = 3u;
constexpr std::uint32_t kDecalBoxesSlot = 4u;
constexpr std::uint32_t kDecalLooksSlot = 5u;

/// Where the draws find each part in the lights' texture: three texels a
/// light, then a texel for each light's shadow, then four for each layer of
/// the local shadow map, then five for each decal.
constexpr std::uint32_t kShadowTexel = 3u * kSceneMaxLocalLights;
constexpr std::uint32_t kMatrixTexel = kShadowTexel + kSceneMaxLocalLights;
constexpr std::uint32_t kDecalTexel = kMatrixTexel + 4u * kSceneMaxLocalShadowLayers;
constexpr std::uint32_t kDataTexels = kDecalTexel + 5u * kSceneMaxDecals;
static_assert(kShadowTexel == 384u && kMatrixTexel == 512u && kDecalTexel == 656u,
              "the scene shaders read the shadows, their matrices and the decals there");

/// The grid: tiles across and down the screen, slices along the view
/// depth, and where the slices end; the last one reaches on without end.
constexpr std::uint32_t kTilesAcross = 16u;
constexpr std::uint32_t kTilesDown = 9u;
constexpr std::uint32_t kSlices = 24u;
constexpr float kSlicesEnd = 300.0f;
/// Light bits a cluster keeps, in 32-bit words, and as many after them for
/// the decals.
constexpr std::uint32_t kWords = (kSceneMaxLocalLights + 31u) / 32u;
static_assert(kWords == 4u && kSceneMaxDecals == 32u * kWords,
              "the shaders read four words of lights and four of decals a cluster");

/// Mirrors cbuffer SagaConstants0 of the cluster shader.
struct ClusterConstants
{
    GpuFloat4x4 view{};
    GpuFloat4x4 invProj{};
    GpuFloat4 grid{};
    GpuFloat4 depth{};
    std::array<GpuFloat4, 3u * kSceneMaxLocalLights> lights{};
};
static_assert(sizeof(ClusterConstants) <= Gfx::kMaxGraphicsInlineConstantBytes);

/// Mirrors cbuffer SagaConstants3 of the cluster shader.
struct ShadowConstants
{
    std::array<GpuFloat4, kSceneMaxLocalLights> shadows{};
    std::array<GpuFloat4, 4u * kSceneMaxLocalShadowLayers> matrices{};
};
static_assert(sizeof(ShadowConstants) <= Gfx::kMaxGraphicsInlineConstantBytes);
static_assert(sizeof(DecalResources::boxes) <= Gfx::kMaxGraphicsInlineConstantBytes &&
              sizeof(DecalResources::looks) <= Gfx::kMaxGraphicsInlineConstantBytes);

void Store(GpuFloat4x4& dst, const ::SagaEngine::Math::Mat4& src) noexcept
{
    std::copy(src.Data(), src.Data() + 16, dst.m);
}

[[nodiscard]] GpuFloat4 F4(const ::SagaEngine::Math::Vec3& v, float w) noexcept
{
    return {v.x, v.y, v.z, w};
}

[[nodiscard]] Gfx::GraphicsBindingLayoutSlot Slot(std::uint32_t slot,
                                                  Gfx::GraphicsBindingType type,
                                                  std::uint32_t constantBytes = 0u)
{
    Gfx::GraphicsBindingLayoutSlot entry{};
    entry.slot = slot;
    entry.stableId = slot + 1u;
    entry.type = type;
    entry.stages = Gfx::kGraphicsShaderStageCompute;
    entry.frequency = Gfx::GraphicsBindingFrequency::Pass;
    entry.constantBytes = constantBytes;
    return entry;
}

void AddTexture(Gfx::GraphicsBindingSetDesc& desc, std::uint32_t slot, Gfx::TextureHandle texture)
{
    Gfx::GraphicsBindingResourceRef ref{};
    ref.slot = slot;
    ref.stableId = slot + 1u;
    ref.kind = Gfx::GraphicsResourceKind::Texture;
    ref.handle = texture;
    desc.resources.push_back(ref);
}

/// The near plane of a perspective projection, or 0 for any other.
[[nodiscard]] float NearPlane(const ::SagaEngine::Math::Mat4& projection) noexcept
{
    // Column-major: element (row r, column c) sits at c * 4 + r. A
    // perspective projection puts -1 in row 3 of column 2.
    const float* m = projection.Data();
    if (std::abs(m[2 * 4 + 3] + 1.0f) > 1e-4f || std::abs(m[2 * 4 + 2]) < 1e-8f)
        return 0.0f;
    const float nearPlane = m[3 * 4 + 2] / m[2 * 4 + 2];
    return std::isfinite(nearPlane) && nearPlane > 0.0f ? nearPlane : 0.0f;
}

} // namespace

bool CreateLocalLightResources(DiligentBackendState& impl)
{
    auto& lights = impl.localLights;
    if (lights.ready)
        return true;
    if (!impl.graphics)
        return false;
    auto& gfx = *impl.graphics;

    Gfx::ShaderDesc shader{};
    shader.debugName = "LocalLightClusters.cs";
    shader.sourceIdentity = "SagaEngine/Render/LocalLightClusters.cs";
    shader.stage = Gfx::ShaderStage::Compute;
    shader.source = "#define SAGA_LIGHT_TEXELS " + std::to_string(3u * kSceneMaxLocalLights) +
                    "\n#define SAGA_SHADOW_TEXEL " + std::to_string(kShadowTexel) +
                    "\n#define SAGA_MATRIX_TEXEL " + std::to_string(kMatrixTexel) +
                    "\n#define SAGA_MAX_LIGHTS " + std::to_string(kSceneMaxLocalLights) +
                    "\n#define SAGA_MAX_SHADOW_LAYERS " +
                    std::to_string(kSceneMaxLocalShadowLayers) + "\n#define SAGA_DECAL_TEXEL " +
                    std::to_string(kDecalTexel) + "\n#define SAGA_MAX_DECALS " +
                    std::to_string(kSceneMaxDecals) + "\n" + LocalLightShaders::kClusterCS;
    lights.shader = gfx.CreateShader(shader);

    Gfx::GraphicsBindingLayoutDesc layout{};
    layout.debugName = "LocalLightClusterLayout";
    layout.slots.push_back(
        Slot(kConstantsSlot, Gfx::GraphicsBindingType::InlineConstants, sizeof(ClusterConstants)));
    layout.slots.push_back(Slot(kDataSlot, Gfx::GraphicsBindingType::StorageTexture));
    layout.slots.push_back(Slot(kClustersSlot, Gfx::GraphicsBindingType::StorageTexture));
    layout.slots.push_back(Slot(
        kShadowConstantsSlot, Gfx::GraphicsBindingType::InlineConstants, sizeof(ShadowConstants)));
    layout.slots.push_back(Slot(
        kDecalBoxesSlot, Gfx::GraphicsBindingType::InlineConstants, sizeof(DecalResources::boxes)));
    layout.slots.push_back(Slot(
        kDecalLooksSlot, Gfx::GraphicsBindingType::InlineConstants, sizeof(DecalResources::looks)));
    lights.layout = gfx.CreateBindingLayout(layout);
    if (lights.shader.IsValid() && lights.layout.IsValid())
        lights.pipeline = gfx.CreatePipeline(
            Gfx::MakeComputePipelineDesc("LocalLightClusters", lights.shader, lights.layout));

    Gfx::TextureDesc data{};
    data.debugName = "LocalLightData";
    data.width = kDataTexels;
    data.height = 1u;
    data.format = Gfx::ResourceFormat::Rgba32Float;
    data.usage = Gfx::TextureUsageFlags::Storage | Gfx::TextureUsageFlags::Sampled;
    lights.data = gfx.CreateTexture(data);
    Gfx::TextureDesc clusters{};
    clusters.debugName = "LocalLightClusters";
    clusters.width = kTilesAcross;
    clusters.height = kTilesDown;
    clusters.depth = kSlices * kWords * 2u;
    clusters.dimension = Gfx::TextureDimension::Texture3D;
    clusters.format = Gfx::ResourceFormat::R32Uint;
    clusters.usage = Gfx::TextureUsageFlags::Storage | Gfx::TextureUsageFlags::Sampled;
    lights.clusters = gfx.CreateTexture(clusters);

    if (lights.pipeline.IsValid() && lights.data.IsValid() && lights.clusters.IsValid())
    {
        Gfx::GraphicsBindingSetDesc set{};
        set.debugName = "LocalLightClusterInputs";
        set.layout = lights.layout;
        AddTexture(set, kDataSlot, lights.data);
        AddTexture(set, kClustersSlot, lights.clusters);
        lights.inputs = gfx.CreateBindingSet(set);
    }
    lights.ready = lights.inputs.IsValid();
    if (!lights.ready)
    {
        LOG_CAT_ERROR(Render, "Local lights: failed to create the cluster pass or its textures");
        DestroyLocalLightResources(impl);
    }
    return lights.ready;
}

void PrepareLocalLights(DiligentBackendState& impl,
                        const Scene::RenderLightingData& lighting,
                        const ::SagaEngine::Math::Vec3& cameraPosition)
{
    auto& out = impl.localLights;
    auto& diag = impl.currentFrameDiagnostics;
    out.count = 0;
    out.shadowLayers = 0;
    std::fill(out.shadows.begin(), out.shadows.end(), GpuFloat4{-1.0f, 0.0f, 0.0f, 0.0f});
    const auto& lights = lighting.localLights;
    std::vector<std::uint32_t> order;
    order.reserve(lights.size());
    for (std::uint32_t i = 0; i < lights.size(); ++i)
    {
        const auto& light = lights[i];
        if (light.intensity > 0.0f && light.range > 0.0f && std::isfinite(light.position.x) &&
            std::isfinite(light.position.y) && std::isfinite(light.position.z))
        {
            order.push_back(i);
        }
    }
    if (order.size() > kSceneMaxLocalLights)
    {
        std::partial_sort(order.begin(),
                          order.begin() + kSceneMaxLocalLights,
                          order.end(),
                          [&](std::uint32_t a, std::uint32_t b) {
                              return (lights[a].position - cameraPosition).LengthSq() <
                                     (lights[b].position - cameraPosition).LengthSq();
                          });
        diag.localLightsDropped += static_cast<std::uint32_t>(order.size() - kSceneMaxLocalLights);
        order.resize(kSceneMaxLocalLights);
    }
    // Without the pass the draws could not read the lights.
    if (!impl.localLights.ready)
    {
        diag.localLightsDropped += static_cast<std::uint32_t>(order.size());
        return;
    }

    for (std::uint32_t slot = 0; slot < order.size(); ++slot)
    {
        const auto& light = lights[order[slot]];
        auto dir = light.direction;
        dir = dir.LengthSq() > 1.0e-8f ? dir.Normalized()
                                       : ::SagaEngine::Math::Vec3{0.0f, -1.0f, 0.0f};
        const bool spot = light.type == Scene::LocalLightType::Spot;
        out.packed[3u * slot] = F4(light.position, light.range);
        out.packed[3u * slot + 1u] = F4(light.color * light.intensity,
                                        spot ? std::clamp(light.outerConeCos, -1.0f, 1.0f) : -2.0f);
        out.packed[3u * slot + 2u] = F4(dir, std::clamp(light.innerConeCos, -1.0f, 1.0f));
        out.sources[slot] = order[slot];
    }
    out.count = static_cast<std::uint32_t>(order.size());
    diag.localLightsUploaded += out.count;
}

void RenderLocalLightGraph(DiligentBackendState& impl,
                           const Scene::Camera& camera,
                           std::uint32_t width,
                           std::uint32_t height,
                           GpuFloat4& grid,
                           GpuFloat4& depth)
{
    SAGA_PROFILE_BLOCK("Render::LocalLights");
    grid = {};
    depth = {};
    auto& lights = impl.localLights;
    auto& decals = impl.decals;
    if (!lights.ready || (lights.count == 0u && decals.count == 0u) || width == 0u || height == 0u)
    {
        decals.count = 0;
        return;
    }

    ClusterConstants constants{};
    Store(constants.view, camera.view);
    ::SagaEngine::Math::Mat4 invProj;
    const float nearPlane = NearPlane(camera.projection);
    const bool clustered = nearPlane > 0.0f && nearPlane < kSlicesEnd &&
                           camera.projection.InverseChecked(invProj);
    if (!clustered)
        invProj = ::SagaEngine::Math::Mat4::Identity();
    Store(constants.invProj, invProj);
    constants.grid = {static_cast<float>(kTilesAcross),
                      static_cast<float>(kTilesDown),
                      static_cast<float>(kSlices),
                      static_cast<float>(lights.count)};
    constants.depth = {clustered ? nearPlane : 1.0f,
                       kSlicesEnd,
                       static_cast<float>(lights.shadowLayers),
                       static_cast<float>(decals.count)};
    std::copy(lights.packed.begin(),
              lights.packed.begin() + 3u * lights.count,
              constants.lights.begin());
    auto shadows = std::make_unique<ShadowConstants>();
    shadows->shadows = lights.shadows;
    shadows->matrices = lights.shadowMatrices;

    auto& graph = impl.frameGraph;
    graph.Clear();
    const auto data = graph.ImportTexture("LocalLightData", lights.data);
    const auto clusters = graph.ImportTexture("LocalLightClusters", lights.clusters);
    bool ran = false;
    graph.AddPass("LocalLights",
                  {},
                  {{data, RG::RGAccess::Write}, {clusters, RG::RGAccess::Write}},
                  [&lights, &decals, &ran, &constants, &shadows](RG::RGPassContext& context) {
                      auto& commands = context.Commands();
                      if (!commands.BeginComputePass())
                          return;
                      constexpr std::uint32_t kThreads = kTilesAcross * kTilesDown * kSlices;
                      static_assert(kThreads >= kDataTexels, "a thread for each texel");
                      const bool ok = commands.SetPipeline(lights.pipeline) &&
                                      commands.SetBindingSet(lights.inputs) &&
                                      commands.SetConstants(kConstantsSlot, constants) &&
                                      commands.SetConstants(kShadowConstantsSlot, *shadows) &&
                                      commands.SetConstants(kDecalBoxesSlot, decals.boxes) &&
                                      commands.SetConstants(kDecalLooksSlot, decals.looks) &&
                                      commands.Dispatch((kThreads + 63u) / 64u, 1u, 1u);
                      ran = commands.EndComputePass() && ok;
                  });
    if (graph.Compile())
    {
        RG::RGFrameExecutionDesc desc{};
        desc.frameAlreadyOpen = true;
        (void)impl.graphExecutor.Execute(graph, *impl.graphics, desc);
    }
    // The pass reads this function's locals; nothing may run it later.
    graph.Clear();
    if (!ran)
    {
        LOG_CAT_ERROR(Render, "Submit: local light pass did not run");
        lights.count = 0;
        decals.count = 0;
        return;
    }
    ++impl.currentFrameDiagnostics.localLightPassExecuted;
    if (!clustered)
        return;
    grid = {static_cast<float>(kTilesAcross),
            static_cast<float>(kTilesDown),
            static_cast<float>(kSlices),
            1.0f};
    depth = {nearPlane,
             static_cast<float>(kSlices) / std::log(kSlicesEnd / nearPlane),
             static_cast<float>(width),
             static_cast<float>(height)};
    impl.currentFrameDiagnostics.localLightClustersBuilt += 1u;
}

Gfx::TextureHandle LocalLightDataInput(const DiligentBackendState& impl) noexcept
{
    return impl.localLights.data;
}

Gfx::TextureHandle LocalLightClusterInput(const DiligentBackendState& impl) noexcept
{
    return impl.localLights.clusters;
}

void DestroyLocalLightResources(DiligentBackendState& impl) noexcept
{
    auto& lights = impl.localLights;
    if (impl.graphics)
    {
        auto& gfx = *impl.graphics;
        if (lights.inputs.IsValid())
            gfx.DestroyBindingSet(lights.inputs);
        for (const auto texture : {lights.data, lights.clusters})
        {
            if (texture.IsValid())
                gfx.DestroyTexture(texture);
        }
        if (lights.pipeline.IsValid())
            gfx.DestroyPipeline(lights.pipeline);
        if (lights.layout.IsValid())
            gfx.DestroyBindingLayout(lights.layout);
        if (lights.shader.IsValid())
            gfx.DestroyShader(lights.shader);
    }
    lights = {};
}

} // namespace SagaEngine::Render::Backend
