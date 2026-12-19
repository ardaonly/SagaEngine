// SPDX-License-Identifier: MPL-2.0
/// @file DiligentAutoExposurePass.cpp
/// @brief Auto exposure as one render graph pass of compute dispatches
///        before tone mapping: the HDR scene is counted into a histogram of
///        log luminance, the band between the darkest half and the
///        brightest 5 % is averaged, and the stored brightness is eased
///        towards it. The result stays on the GPU; the tone map reads it.

#include "SagaEngine/Core/Profiling/ProfilerMacros.h"
#include "SagaEngine/Render/Backend/Diligent/DiligentRenderBackendPrivate.h"

#include <algorithm>
#include <string>

#include "DiligentAutoExposureShaders.inl"

namespace SagaEngine::Render::Backend
{

namespace
{

// Binding slots. The histogram reads the scene from slot 1 and writes the
// tiles in 2; the adaptation reads the tiles and writes the brightness in 3.
constexpr std::uint32_t kConstantsSlot = 0u;
constexpr std::uint32_t kSceneSlot = 1u;
constexpr std::uint32_t kTilesSlot = 2u;
constexpr std::uint32_t kAdaptedSlot = 3u;

constexpr std::uint32_t kBins = 256u;
constexpr std::uint32_t kTileSize = 64u;

// Unreal's defaults: the darkest half of the pixels and the brightest 5 %
// are left out of the average, so a dark corner or the sun does not move it.
constexpr float kLowShare = 0.5f;
constexpr float kHighShare = 0.95f;

/// EV100 to log2 luminance: EV100 = log2(L * 100 / 12.5).
constexpr float kEv100ToLog2 = -3.0f;

/// Mirrors cbuffer SagaConstants0 of the auto exposure shaders.
struct ExposureConstants
{
    GpuFloat4 range{}; ///< min and max log2 luminance, 1 / (max - min), tile rows
    GpuFloat4 adapt{}; ///< shares left out and kept, log2 it may fall and rise
    GpuFloat4 size{};  ///< scene size in pixels, tiles across
};

[[nodiscard]] Gfx::ShaderHandle CompileComputeShader(Gfx::IGraphicsBackend& gfx,
                                                     const char* name,
                                                     const char* identity,
                                                     const char* body)
{
    std::string source = AutoExposureShaders::kCommon;
    source += body;

    Gfx::ShaderDesc desc{};
    desc.debugName = name;
    desc.sourceIdentity = identity;
    desc.stage = Gfx::ShaderStage::Compute;
    desc.source = std::move(source);
    return gfx.CreateShader(desc);
}

void AddSlot(Gfx::GraphicsBindingLayoutDesc& layout,
             std::uint32_t slot,
             Gfx::GraphicsBindingType type)
{
    Gfx::GraphicsBindingLayoutSlot entry{};
    entry.slot = slot;
    entry.stableId = slot + 1u;
    entry.type = type;
    entry.stages = Gfx::kGraphicsShaderStageCompute;
    entry.frequency = Gfx::GraphicsBindingFrequency::Pass;
    if (type == Gfx::GraphicsBindingType::InlineConstants)
        entry.constantBytes = sizeof(ExposureConstants);
    layout.slots.push_back(entry);
}

[[nodiscard]] Gfx::GraphicsBindingLayoutDesc MakeLayout(const char* name, bool adapt)
{
    Gfx::GraphicsBindingLayoutDesc layout{};
    layout.debugName = name;
    AddSlot(layout, kConstantsSlot, Gfx::GraphicsBindingType::InlineConstants);
    if (!adapt)
        AddSlot(layout, kSceneSlot, Gfx::GraphicsBindingType::SampledTexture);
    AddSlot(layout, kTilesSlot, Gfx::GraphicsBindingType::StorageTexture);
    if (adapt)
        AddSlot(layout, kAdaptedSlot, Gfx::GraphicsBindingType::StorageTexture);
    return layout;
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

[[nodiscard]] Gfx::TextureHandle CreateStorage(Gfx::IGraphicsBackend& gfx,
                                               const char* name,
                                               Gfx::ResourceFormat format,
                                               std::uint32_t width,
                                               std::uint32_t height)
{
    Gfx::TextureDesc desc{};
    desc.debugName = name;
    desc.width = width;
    desc.height = height;
    desc.format = format;
    desc.usage = Gfx::TextureUsageFlags::Storage | Gfx::TextureUsageFlags::Sampled;
    return gfx.CreateTexture(desc);
}

/// Shaders, layouts, pipelines and the stored brightness. Made the first
/// time auto exposure runs.
[[nodiscard]] bool EnsureSharedResources(DiligentBackendState& impl)
{
    auto& exposure = impl.autoExposure;
    if (exposure.sharedReady)
        return true;
    if (exposure.sharedFailed)
        return false;

    auto& gfx = *impl.graphics;
    exposure.histogramCS = CompileComputeShader(gfx,
                                                "Exposure Histogram CS",
                                                "SagaEngine/Render/ExposureHistogram.cs",
                                                AutoExposureShaders::kHistogramCS);
    exposure.adaptCS = CompileComputeShader(gfx,
                                            "Exposure Adapt CS",
                                            "SagaEngine/Render/ExposureAdapt.cs",
                                            AutoExposureShaders::kAdaptCS);
    exposure.histogramLayout = gfx.CreateBindingLayout(
        MakeLayout("ExposureHistogramLayout", false));
    exposure.adaptLayout = gfx.CreateBindingLayout(MakeLayout("ExposureAdaptLayout", true));
    if (exposure.histogramCS.IsValid() && exposure.histogramLayout.IsValid())
        exposure.histogram = gfx.CreatePipeline(Gfx::MakeComputePipelineDesc(
            "ExposureHistogram", exposure.histogramCS, exposure.histogramLayout));
    if (exposure.adaptCS.IsValid() && exposure.adaptLayout.IsValid())
        exposure.adapt = gfx.CreatePipeline(
            Gfx::MakeComputePipelineDesc("ExposureAdapt", exposure.adaptCS, exposure.adaptLayout));
    exposure.adapted = CreateStorage(gfx, "ExposureAdapted", Gfx::ResourceFormat::R32Float, 1u, 1u);

    exposure.sharedReady = exposure.histogram.IsValid() && exposure.adapt.IsValid() &&
                           exposure.adapted.IsValid();
    if (!exposure.sharedReady)
    {
        // Remembered, so a device that cannot build it is not asked again
        // every frame; the frame keeps its manual exposure.
        LOG_CAT_ERROR(Render, "Auto exposure: failed to create shaders, layouts or pipelines");
        exposure.sharedFailed = true;
    }
    return exposure.sharedReady;
}

void ReleaseTiles(DiligentBackendState& impl) noexcept
{
    auto& exposure = impl.autoExposure;
    if (impl.graphics)
    {
        auto& gfx = *impl.graphics;
        for (const auto set : {exposure.histogramInputs, exposure.adaptInputs})
        {
            if (set.IsValid())
                gfx.DestroyBindingSet(set);
        }
        if (exposure.tiles.IsValid())
            gfx.DestroyTexture(exposure.tiles);
    }
    exposure.histogramInputs = {};
    exposure.adaptInputs = {};
    exposure.tiles = {};
    exposure.tilesX = 0;
    exposure.tilesY = 0;
    exposure.sceneColor = {};
}

/// Tiles for the scene's size and the sets that read the scene and them.
[[nodiscard]] bool EnsureTiles(DiligentBackendState& impl)
{
    auto& exposure = impl.autoExposure;
    const auto& scene = impl.hdrTarget;
    const std::uint32_t tilesX = (scene.width + kTileSize - 1u) / kTileSize;
    const std::uint32_t tilesY = (scene.height + kTileSize - 1u) / kTileSize;
    if (exposure.tiles.IsValid() && exposure.tilesX == tilesX && exposure.tilesY == tilesY &&
        exposure.sceneColor.index == scene.color.index &&
        exposure.sceneColor.generation == scene.color.generation)
        return true;

    ReleaseTiles(impl);
    auto& gfx = *impl.graphics;
    exposure.tiles = CreateStorage(
        gfx, "ExposureHistogram", Gfx::ResourceFormat::R32Uint, kBins, tilesX * tilesY);

    Gfx::GraphicsBindingSetDesc histogram{};
    histogram.debugName = "ExposureHistogramInputs";
    histogram.layout = exposure.histogramLayout;
    AddTexture(histogram, kSceneSlot, scene.color);
    AddTexture(histogram, kTilesSlot, exposure.tiles);

    Gfx::GraphicsBindingSetDesc adapt{};
    adapt.debugName = "ExposureAdaptInputs";
    adapt.layout = exposure.adaptLayout;
    AddTexture(adapt, kTilesSlot, exposure.tiles);
    AddTexture(adapt, kAdaptedSlot, exposure.adapted);

    if (exposure.tiles.IsValid())
    {
        exposure.histogramInputs = gfx.CreateBindingSet(histogram);
        exposure.adaptInputs = gfx.CreateBindingSet(adapt);
    }
    if (!exposure.histogramInputs.IsValid() || !exposure.adaptInputs.IsValid())
    {
        LOG_CAT_ERROR(Render, "Auto exposure: failed to create its histogram or binding sets");
        ReleaseTiles(impl);
        return false;
    }
    exposure.tilesX = tilesX;
    exposure.tilesY = tilesY;
    exposure.sceneColor = scene.color;
    return true;
}

[[nodiscard]] ExposureConstants MakeConstants(const Scene::PostProcessData& post,
                                              float frameSeconds,
                                              bool snap,
                                              std::uint32_t sceneWidth,
                                              std::uint32_t sceneHeight,
                                              std::uint32_t tilesX,
                                              std::uint32_t tilesY) noexcept
{
    const float minLog2 = post.autoExposureMinEv + kEv100ToLog2;
    const float maxLog2 = std::max(post.autoExposureMaxEv + kEv100ToLog2, minLog2 + 1.0f);
    // The speeds are in EV per second, and one EV is one step of log2.
    ExposureConstants constants{};
    constants.range = {
        minLog2, maxLog2, 1.0f / (maxLog2 - minLog2), static_cast<float>(tilesX * tilesY)};
    constants.adapt = {kLowShare,
                       kHighShare,
                       snap ? -1.0f : std::max(post.adaptationSpeedDarker, 0.0f) * frameSeconds,
                       snap ? -1.0f : std::max(post.adaptationSpeedBrighter, 0.0f) * frameSeconds};
    constants.size = {static_cast<float>(sceneWidth),
                      static_cast<float>(sceneHeight),
                      static_cast<float>(tilesX),
                      0.0f};
    return constants;
}

[[nodiscard]] bool Run(Gfx::GraphicsCommandList& commands,
                       Gfx::PipelineHandle pipeline,
                       Gfx::BindingSetHandle inputs,
                       const ExposureConstants& constants,
                       std::uint32_t groupsX,
                       std::uint32_t groupsY)
{
    return commands.SetPipeline(pipeline) && commands.SetBindingSet(inputs) &&
           commands.SetConstants(kConstantsSlot, constants) &&
           commands.Dispatch(groupsX, groupsY, 1u);
}

} // namespace

Gfx::TextureHandle AddAutoExposurePass(DiligentBackendState& impl,
                                       const Scene::PostProcessData& post,
                                       float frameSeconds)
{
    auto& exposure = impl.autoExposure;
    if (post.exposureMode != Scene::ExposureMode::Auto || !impl.graphics ||
        !impl.hdrTarget.color.IsValid() || !EnsureSharedResources(impl) || !EnsureTiles(impl))
    {
        // A later switch back to auto starts from the scene, not from an
        // old brightness.
        exposure.hasHistory = false;
        return {};
    }

    const bool snap = !exposure.hasHistory || !(frameSeconds > 0.0f);
    const auto constants = MakeConstants(post,
                                         frameSeconds,
                                         snap,
                                         impl.hdrTarget.width,
                                         impl.hdrTarget.height,
                                         exposure.tilesX,
                                         exposure.tilesY);

    auto& graph = impl.frameGraph;
    const auto scene = graph.ImportTexture("HdrSceneColor", impl.hdrTarget.color);
    const auto tiles = graph.ImportTexture("ExposureHistogram", exposure.tiles);
    const auto adapted = graph.ImportTexture("Exposure", exposure.adapted);
    graph.AddPass("AutoExposure",
                  {{scene, RG::RGAccess::Read}},
                  {{tiles, RG::RGAccess::Write}, {adapted, RG::RGAccess::Write}},
                  [&exposure, &diagnostics = impl.currentFrameDiagnostics, constants](
                      RG::RGPassContext& context) {
                      SAGA_PROFILE_BLOCK("Render::AutoExposure");
                      auto& commands = context.Commands();
                      if (!commands.BeginComputePass())
                          return;
                      bool ok = Run(commands,
                                    exposure.histogram,
                                    exposure.histogramInputs,
                                    constants,
                                    exposure.tilesX,
                                    exposure.tilesY);
                      ok = ok &&
                           Run(commands, exposure.adapt, exposure.adaptInputs, constants, 1u, 1u);
                      if (commands.EndComputePass() && ok)
                      {
                          exposure.hasHistory = true;
                          ++diagnostics.autoExposurePassExecuted;
                      }
                  });
    return exposure.adapted;
}

void DestroyAutoExposureResources(DiligentBackendState& impl, bool everything) noexcept
{
    ReleaseTiles(impl);
    if (!everything)
        return;
    auto& exposure = impl.autoExposure;
    if (impl.graphics)
    {
        auto& gfx = *impl.graphics;
        for (const auto pipeline : {exposure.histogram, exposure.adapt})
        {
            if (pipeline.IsValid())
                gfx.DestroyPipeline(pipeline);
        }
        for (const auto layout : {exposure.histogramLayout, exposure.adaptLayout})
        {
            if (layout.IsValid())
                gfx.DestroyBindingLayout(layout);
        }
        for (const auto shader : {exposure.histogramCS, exposure.adaptCS})
        {
            if (shader.IsValid())
                gfx.DestroyShader(shader);
        }
        if (exposure.adapted.IsValid())
            gfx.DestroyTexture(exposure.adapted);
    }
    exposure = {};
}

} // namespace SagaEngine::Render::Backend
