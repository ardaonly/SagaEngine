// SPDX-License-Identifier: MPL-2.0
/// @file DiligentVolumetricFogPass.cpp
/// @brief Volumetric fog as one render graph pass before the opaque draws:
///        a compute shader lights each cell of a grid that follows the view
///        with the sky and the shadowed sun, and a second one gathers the
///        cells along each column into the light and transmittance the
///        scene and the sky read.

#include "SagaEngine/Core/Profiling/ProfilerMacros.h"
#include "SagaEngine/Render/Backend/Diligent/DiligentRenderBackendPrivate.h"

#include <algorithm>
#include <string>

#include "DiligentVolumetricFogShaders.inl"

namespace SagaEngine::Render::Backend
{

namespace
{

constexpr std::uint32_t kFrameSlot = 0u;
constexpr std::uint32_t kGridSlot = 2u;
constexpr std::uint32_t kShadowSlot = 3u;
constexpr std::uint32_t kShadowSamplerSlot = 4u;
constexpr std::uint32_t kWrittenSlot = 5u;
constexpr std::uint32_t kCellsSlot = 6u;

/// The grid's reach in metres of view depth, the share of the fog's light
/// that comes from the sun when there is one, and the most anisotropy.
constexpr float kRange = 100.0f;
constexpr float kSunShare = 0.6f;
constexpr float kMostAnisotropy = 0.9f;

/// Mirrors cbuffer SagaConstants2 of the fog shaders.
struct GridConstants
{
    GpuFloat4 grid{};
    GpuFloat4 light{};
};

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

/// The frame and grid constants that both shaders read, and the slots
/// that differ.
[[nodiscard]] Gfx::GraphicsBindingLayoutDesc FogLayout(bool inject)
{
    using Type = Gfx::GraphicsBindingType;
    Gfx::GraphicsBindingLayoutDesc layout{};
    layout.debugName = inject ? "VolumetricFogInjectLayout" : "VolumetricFogIntegrateLayout";
    layout.slots.push_back(Slot(kFrameSlot, Type::InlineConstants, sizeof(GpuFrameConstants)));
    layout.slots.push_back(Slot(kGridSlot, Type::InlineConstants, sizeof(GridConstants)));
    if (inject)
    {
        auto shadow = Slot(kShadowSlot, Type::SampledTexture);
        shadow.pairedSamplerSlot = kShadowSamplerSlot;
        layout.slots.push_back(shadow);
        layout.slots.push_back(Slot(kShadowSamplerSlot, Type::Sampler));
    }
    else
    {
        layout.slots.push_back(Slot(kCellsSlot, Type::SampledTexture));
    }
    layout.slots.push_back(Slot(kWrittenSlot, Type::StorageTexture));
    return layout;
}

/// The shaders, their layouts and pipelines. Made the first time the fog
/// runs.
[[nodiscard]] bool EnsureSharedResources(DiligentBackendState& impl)
{
    auto& fog = impl.volumetricFog;
    if (fog.sharedReady)
        return true;
    if (fog.sharedFailed)
        return false;

    auto& gfx = *impl.graphics;
    const std::string common = SceneCommonShaderSource() + VolumetricFogShaders::kGridHLSL;
    const auto compile = [&](const char* name, const char* body) {
        Gfx::ShaderDesc desc{};
        desc.debugName = name;
        desc.sourceIdentity = std::string("SagaEngine/Render/") + name;
        desc.stage = Gfx::ShaderStage::Compute;
        desc.source = common + body;
        return gfx.CreateShader(desc);
    };
    fog.injectCS = compile("VolumetricFogInject.cs", VolumetricFogShaders::kInjectCS);
    fog.integrateCS = compile("VolumetricFogIntegrate.cs", VolumetricFogShaders::kIntegrateCS);
    fog.injectLayout = gfx.CreateBindingLayout(FogLayout(true));
    fog.integrateLayout = gfx.CreateBindingLayout(FogLayout(false));
    if (fog.injectCS.IsValid() && fog.injectLayout.IsValid())
        fog.inject = gfx.CreatePipeline(
            Gfx::MakeComputePipelineDesc("VolumetricFogInject", fog.injectCS, fog.injectLayout));
    if (fog.integrateCS.IsValid() && fog.integrateLayout.IsValid())
        fog.integrate = gfx.CreatePipeline(Gfx::MakeComputePipelineDesc(
            "VolumetricFogIntegrate", fog.integrateCS, fog.integrateLayout));

    fog.sharedReady = fog.inject.IsValid() && fog.integrate.IsValid();
    if (!fog.sharedReady)
    {
        // Remembered, so a device that cannot build them is not asked again
        // every frame; the scene keeps the height fog.
        LOG_CAT_ERROR(Render, "Volumetric fog: failed to create the shaders or pipelines");
        fog.sharedFailed = true;
    }
    return fog.sharedReady;
}

void ReleaseTargets(DiligentBackendState& impl) noexcept
{
    auto& fog = impl.volumetricFog;
    if (impl.graphics)
    {
        for (const auto set : {fog.injectInputs, fog.integrateInputs})
        {
            if (set.IsValid())
                impl.graphics->DestroyBindingSet(set);
        }
        for (const auto texture : {fog.cells, fog.integrated})
        {
            if (texture.IsValid())
                impl.graphics->DestroyTexture(texture);
        }
    }
    fog.injectInputs = {};
    fog.integrateInputs = {};
    fog.cells = {};
    fog.integrated = {};
    fog.shadowMap = {};
    fog.width = 0;
    fog.height = 0;
    fog.slices = 0;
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

/// The two grids of `quality`'s size and the sets that read the shadow map
/// and the cells, made again when either changes.
[[nodiscard]] bool EnsureTargets(DiligentBackendState& impl,
                                 const Quality::VolumetricFogQuality& quality)
{
    auto& fog = impl.volumetricFog;
    const auto shadowMap = impl.shadow.texture.IsValid() ? impl.shadow.texture
                                                         : impl.sceneDraws.shadowFallback;
    if (fog.injectInputs.IsValid() && fog.width == quality.width && fog.height == quality.height &&
        fog.slices == quality.slices && fog.shadowMap.index == shadowMap.index &&
        fog.shadowMap.generation == shadowMap.generation)
        return true;

    ReleaseTargets(impl);
    auto& gfx = *impl.graphics;
    Gfx::TextureDesc grid{};
    grid.width = quality.width;
    grid.height = quality.height;
    grid.depth = quality.slices;
    grid.dimension = Gfx::TextureDimension::Texture3D;
    grid.format = Gfx::ResourceFormat::Rgba16Float;
    grid.usage = Gfx::TextureUsageFlags::Storage | Gfx::TextureUsageFlags::Sampled;
    grid.debugName = "VolumetricFogCells";
    fog.cells = gfx.CreateTexture(grid);
    grid.debugName = "VolumetricFogIntegrated";
    fog.integrated = gfx.CreateTexture(grid);
    if (fog.cells.IsValid() && fog.integrated.IsValid())
    {
        Gfx::GraphicsBindingSetDesc inject{};
        inject.debugName = "VolumetricFogInjectInputs";
        inject.layout = fog.injectLayout;
        AddTexture(inject, kShadowSlot, shadowMap);
        Gfx::GraphicsBindingResourceRef sampler{};
        sampler.slot = kShadowSamplerSlot;
        sampler.stableId = kShadowSamplerSlot + 1u;
        sampler.kind = Gfx::GraphicsResourceKind::Sampler;
        sampler.handle = impl.sceneDraws.shadowSampler;
        inject.resources.push_back(sampler);
        AddTexture(inject, kWrittenSlot, fog.cells);
        fog.injectInputs = gfx.CreateBindingSet(inject);

        Gfx::GraphicsBindingSetDesc integrate{};
        integrate.debugName = "VolumetricFogIntegrateInputs";
        integrate.layout = fog.integrateLayout;
        AddTexture(integrate, kCellsSlot, fog.cells);
        AddTexture(integrate, kWrittenSlot, fog.integrated);
        fog.integrateInputs = gfx.CreateBindingSet(integrate);
    }
    if (!fog.injectInputs.IsValid() || !fog.integrateInputs.IsValid())
    {
        LOG_CAT_ERROR(Render, "Volumetric fog: failed to create its grids or their sets");
        ReleaseTargets(impl);
        return false;
    }
    fog.width = quality.width;
    fog.height = quality.height;
    fog.slices = quality.slices;
    fog.shadowMap = shadowMap;
    return true;
}

} // namespace

bool PrepareVolumetricFog(DiligentBackendState& impl,
                          const Quality::VolumetricFogQuality& quality,
                          const Scene::FogData& fogData,
                          bool sun,
                          VolumetricFogFrame& frame)
{
    frame = {};
    if (!quality.enabled || !fogData.enabled || !impl.graphics ||
        !impl.sceneDraws.layouts[0].IsValid())
        return false;
    if (!EnsureSharedResources(impl) || !EnsureTargets(impl, quality))
        return false;

    frame.active = true;
    frame.cells = {quality.width, quality.height, quality.slices};
    frame.range = kRange;
    frame.grid = {static_cast<float>(quality.width),
                  static_cast<float>(quality.height),
                  static_cast<float>(quality.slices),
                  kRange};
    frame.light = {
        std::clamp(fogData.anisotropy, 0.0f, kMostAnisotropy), sun ? kSunShare : 0.0f, 0.0f, 0.0f};
    return true;
}

RG::RGResourceId AddVolumetricFogPass(DiligentBackendState& impl,
                                      const VolumetricFogFrame& frame,
                                      const GpuFrameConstants& frameConstants)
{
    auto& graph = impl.frameGraph;
    const auto integrated = graph.ImportTexture("VolumetricFogIntegrated",
                                                impl.volumetricFog.integrated);
    const auto cells = graph.ImportTexture("VolumetricFogCells", impl.volumetricFog.cells);
    const GridConstants grid{frame.grid, frame.light};
    graph.AddPass("VolumetricFog",
                  {},
                  {{cells, RG::RGAccess::Write}, {integrated, RG::RGAccess::Write}},
                  [&fog = impl.volumetricFog,
                   &diagnostics = impl.currentFrameDiagnostics,
                   &frameConstants,
                   grid,
                   cellCount = frame.cells](RG::RGPassContext& context) {
                      SAGA_PROFILE_BLOCK("Render::VolumetricFog");
                      auto& commands = context.Commands();
                      if (!commands.BeginComputePass())
                          return;
                      const auto groupsX = (cellCount[0] + 7u) / 8u;
                      const auto groupsY = (cellCount[1] + 7u) / 8u;
                      bool ok = commands.SetPipeline(fog.inject) &&
                                commands.SetBindingSet(fog.injectInputs) &&
                                commands.SetConstants(kFrameSlot, frameConstants) &&
                                commands.SetConstants(kGridSlot, grid) &&
                                commands.Dispatch(groupsX, groupsY, cellCount[2]);
                      ok = ok && commands.SetPipeline(fog.integrate) &&
                           commands.SetBindingSet(fog.integrateInputs) &&
                           commands.SetConstants(kFrameSlot, frameConstants) &&
                           commands.SetConstants(kGridSlot, grid) &&
                           commands.Dispatch(groupsX, groupsY, 1u);
                      if (commands.EndComputePass() && ok)
                      {
                          ++diagnostics.volumetricFogPassExecuted;
                          diagnostics.volumetricFogWidth = cellCount[0];
                          diagnostics.volumetricFogHeight = cellCount[1];
                          diagnostics.volumetricFogSlices = cellCount[2];
                      }
                  });
    return integrated;
}

Gfx::TextureHandle VolumetricFogInput(const DiligentBackendState& impl) noexcept
{
    return impl.volumetricFog.integrated.IsValid() ? impl.volumetricFog.integrated
                                                   : impl.sceneDraws.volumetricFogFallback;
}

void DestroyVolumetricFogResources(DiligentBackendState& impl, bool everything) noexcept
{
    ReleaseTargets(impl);
    if (!everything)
        return;
    auto& fog = impl.volumetricFog;
    if (impl.graphics)
    {
        auto& gfx = *impl.graphics;
        for (const auto pipeline : {fog.inject, fog.integrate})
        {
            if (pipeline.IsValid())
                gfx.DestroyPipeline(pipeline);
        }
        for (const auto layout : {fog.injectLayout, fog.integrateLayout})
        {
            if (layout.IsValid())
                gfx.DestroyBindingLayout(layout);
        }
        for (const auto shader : {fog.injectCS, fog.integrateCS})
        {
            if (shader.IsValid())
                gfx.DestroyShader(shader);
        }
    }
    fog = {};
}

} // namespace SagaEngine::Render::Backend
