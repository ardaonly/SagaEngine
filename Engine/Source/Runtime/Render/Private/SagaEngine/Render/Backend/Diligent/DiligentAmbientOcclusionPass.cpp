// SPDX-License-Identifier: MPL-2.0
/// @file DiligentAmbientOcclusionPass.cpp
/// @brief GTAO ambient occlusion as one render graph pass of compute
///        dispatches before the opaque draws: the scene depth is turned into
///        view-space depth mips, searched for occluders, and blurred along
///        its edges into the visibility the opaque draws read. The shader is
///        the unmodified upstream XeGTAO under Vendor/XeGTAO (MIT).

#include "SagaEngine/Core/Profiling/ProfilerMacros.h"
#include "SagaEngine/Render/Backend/Diligent/DiligentRenderBackendPrivate.h"

#include "DiligentAmbientOcclusionShaders.inl"
// Generated at configure time from Vendor/XeGTAO (kXeGtaoHeaderText and
// kXeGtaoShaderText).
#include "SagaEngine/Render/Gtao/XeGtaoHeaderText.inl"
#include "SagaEngine/Render/Gtao/XeGtaoShaderText.inl"

// The same header on the C++ side fills the shader's constants.
#include "XeGTAO.h"

#include <regex>
#include <string>
#include <string_view>

namespace SagaEngine::Render::Backend
{

namespace
{

// Binding slots of every GTAO layout. Constants sit in slot 0, the first
// texture in 1 with its sampler in 2. The other slots differ per stage.
constexpr std::uint32_t kConstantsSlot = 0u;
constexpr std::uint32_t kSourceSlot = 1u;
constexpr std::uint32_t kSamplerSlot = 2u;
constexpr std::uint32_t kPrefilterFirstMipSlot = 3u;
constexpr std::uint32_t kMainTermSlot = 3u;
constexpr std::uint32_t kMainEdgesSlot = 4u;
constexpr std::uint32_t kDenoiseEdgesSlot = 3u;
constexpr std::uint32_t kDenoiseOutputSlot = 5u;

constexpr std::uint32_t kDepthMips = XE_GTAO_DEPTH_MIP_LEVELS;
constexpr std::uint32_t kGroupSize = XE_GTAO_NUMTHREADS_X;
static_assert(XE_GTAO_NUMTHREADS_X == XE_GTAO_NUMTHREADS_Y);
static_assert(sizeof(XeGTAO::GTAOConstants) % 16u == 0u);

/// The smallest side GTAO searches: its five depth mips need at least 16.
constexpr std::uint32_t kMinExtent = 1u << (kDepthMips - 1u);

[[nodiscard]] constexpr Gfx::GraphicsBindingStableId StableId(std::uint32_t slot) noexcept
{
    return slot + 1u;
}

[[nodiscard]] std::string_view Embedded(const unsigned char* text, std::size_t size) noexcept
{
    // The generated arrays end with a zero byte that is not part of the file.
    return {reinterpret_cast<const char*>(text), size - 1u};
}

/// XeGTAO.hlsli with XeGTAO.h in place of its include line. glslang, which
/// turns HLSL into SPIR-V for Vulkan, reads a swizzled integer such as
/// `2.xx` as the float `2.` followed by a name, so those get parentheses:
/// `(2).xx` means the same to every HLSL compiler.
[[nodiscard]] std::string XeGtaoSource()
{
    std::string source(Embedded(kXeGtaoShaderText, sizeof(kXeGtaoShaderText)));
    static constexpr std::string_view kInclude = "#include \"XeGTAO.h\"";
    const auto at = source.find(kInclude);
    if (at != std::string::npos)
        source.replace(at, kInclude.size(), Embedded(kXeGtaoHeaderText, sizeof(kXeGtaoHeaderText)));
    static const std::regex kIntegerSwizzle(R"((^|[^\w.])(\d+)\.([xyzw]{2,4})\b)");
    return std::regex_replace(source, kIntegerSwizzle, "$1($2).$3");
}

/// Slices and steps per slice of each level, as upstream's vaGTAO.hlsl sets
/// them.
[[nodiscard]] std::string LevelDefines(Quality::AmbientOcclusionLevel level)
{
    switch (level)
    {
    case Quality::AmbientOcclusionLevel::Low:
        return "#define SAGA_GTAO_SLICES 1\n#define SAGA_GTAO_STEPS 2\n";
    case Quality::AmbientOcclusionLevel::Medium:
        return "#define SAGA_GTAO_SLICES 2\n#define SAGA_GTAO_STEPS 2\n";
    case Quality::AmbientOcclusionLevel::High:
        return "#define SAGA_GTAO_SLICES 3\n#define SAGA_GTAO_STEPS 3\n";
    case Quality::AmbientOcclusionLevel::Ultra:
        break;
    }
    return "#define SAGA_GTAO_SLICES 9\n#define SAGA_GTAO_STEPS 3\n";
}

[[nodiscard]] Gfx::ShaderHandle CompileGtaoShader(Gfx::IGraphicsBackend& gfx,
                                                  const char* name,
                                                  const std::string& defines,
                                                  const char* entry)
{
    std::string source = GtaoShaders::kGtaoPrelude;
    source += defines;
    source += XeGtaoSource();
    source += GtaoShaders::kGtaoConstants;
    source += entry;

    Gfx::ShaderDesc desc{};
    desc.debugName = name;
    desc.sourceIdentity = std::string("SagaEngine/Render/") + name;
    desc.stage = Gfx::ShaderStage::Compute;
    desc.source = std::move(source);
    return gfx.CreateShader(desc);
}

void AddSlot(Gfx::GraphicsBindingLayoutDesc& layout,
             std::uint32_t slot,
             Gfx::GraphicsBindingType type,
             std::uint32_t pairedSampler = Gfx::kInvalidGraphicsBindingSlot)
{
    Gfx::GraphicsBindingLayoutSlot entry{};
    entry.slot = slot;
    entry.stableId = StableId(slot);
    entry.type = type;
    entry.stages = Gfx::kGraphicsShaderStageCompute;
    entry.frequency = Gfx::GraphicsBindingFrequency::Pass;
    entry.pairedSamplerSlot = pairedSampler;
    if (type == Gfx::GraphicsBindingType::InlineConstants)
        entry.constantBytes = sizeof(XeGTAO::GTAOConstants);
    layout.slots.push_back(entry);
}

/// The constants and the first texture with its sampler, which every stage
/// reads; `storageSlots` storage textures and the extra sampled ones follow.
[[nodiscard]] Gfx::GraphicsBindingLayoutDesc MakeLayout(
    const char* name,
    std::initializer_list<std::uint32_t> sampledSlots,
    std::initializer_list<std::uint32_t> storageSlots)
{
    Gfx::GraphicsBindingLayoutDesc layout{};
    layout.debugName = name;
    AddSlot(layout, kConstantsSlot, Gfx::GraphicsBindingType::InlineConstants);
    AddSlot(layout, kSourceSlot, Gfx::GraphicsBindingType::SampledTexture, kSamplerSlot);
    AddSlot(layout, kSamplerSlot, Gfx::GraphicsBindingType::Sampler);
    for (const auto slot : sampledSlots)
        AddSlot(layout, slot, Gfx::GraphicsBindingType::SampledTexture);
    for (const auto slot : storageSlots)
        AddSlot(layout, slot, Gfx::GraphicsBindingType::StorageTexture);
    return layout;
}

void AddTexture(Gfx::GraphicsBindingSetDesc& desc,
                std::uint32_t slot,
                Gfx::TextureHandle texture,
                std::uint16_t mip = 0u)
{
    Gfx::GraphicsBindingResourceRef ref{};
    ref.slot = slot;
    ref.stableId = StableId(slot);
    ref.kind = Gfx::GraphicsResourceKind::Texture;
    ref.handle = texture;
    ref.mipLevel = mip;
    desc.resources.push_back(ref);
}

[[nodiscard]] Gfx::GraphicsBindingSetDesc MakeSet(const char* name,
                                                  Gfx::BindingLayoutHandle layout,
                                                  Gfx::TextureHandle source,
                                                  Gfx::SamplerHandle sampler)
{
    Gfx::GraphicsBindingSetDesc desc{};
    desc.debugName = name;
    desc.layout = layout;
    AddTexture(desc, kSourceSlot, source);
    Gfx::GraphicsBindingResourceRef samplerRef{};
    samplerRef.slot = kSamplerSlot;
    samplerRef.stableId = StableId(kSamplerSlot);
    samplerRef.kind = Gfx::GraphicsResourceKind::Sampler;
    samplerRef.handle = sampler;
    desc.resources.push_back(samplerRef);
    return desc;
}

/// Shaders, layouts, the sampler and the pipelines that do not depend on
/// the level. Made the first time GTAO runs.
[[nodiscard]] bool EnsureSharedResources(DiligentBackendState& impl)
{
    auto& ao = impl.ambientOcclusion;
    if (ao.sharedReady)
        return true;
    if (ao.sharedFailed)
        return false;

    auto& gfx = *impl.graphics;
    ao.prefilterCS = CompileGtaoShader(gfx, "GTAO Prefilter CS", {}, GtaoShaders::kPrefilterEntry);
    ao.denoiseCS = CompileGtaoShader(
        gfx, "GTAO Denoise CS", "#define SAGA_GTAO_LAST_PASS false\n", GtaoShaders::kDenoiseEntry);
    ao.denoiseLastCS = CompileGtaoShader(gfx,
                                         "GTAO Denoise Last CS",
                                         "#define SAGA_GTAO_LAST_PASS true\n",
                                         GtaoShaders::kDenoiseEntry);

    ao.prefilterLayout = gfx.CreateBindingLayout(MakeLayout("GtaoPrefilterLayout",
                                                            {},
                                                            {kPrefilterFirstMipSlot,
                                                             kPrefilterFirstMipSlot + 1u,
                                                             kPrefilterFirstMipSlot + 2u,
                                                             kPrefilterFirstMipSlot + 3u,
                                                             kPrefilterFirstMipSlot + 4u}));
    ao.mainLayout = gfx.CreateBindingLayout(
        MakeLayout("GtaoMainLayout", {}, {kMainTermSlot, kMainEdgesSlot}));
    ao.denoiseLayout = gfx.CreateBindingLayout(
        MakeLayout("GtaoDenoiseLayout", {kDenoiseEdgesSlot}, {kDenoiseOutputSlot}));

    Gfx::SamplerDesc point{};
    point.debugName = "GtaoPointSampler";
    point.minFilter = Gfx::FilterMode::Nearest;
    point.magFilter = Gfx::FilterMode::Nearest;
    ao.pointSampler = gfx.CreateSampler(point);

    const auto pipeline =
        [&gfx](const char* name, Gfx::ShaderHandle shader, Gfx::BindingLayoutHandle layout) {
            return shader.IsValid() && layout.IsValid()
                       ? gfx.CreatePipeline(Gfx::MakeComputePipelineDesc(name, shader, layout))
                       : Gfx::PipelineHandle{};
        };
    ao.prefilter = pipeline("GtaoPrefilter", ao.prefilterCS, ao.prefilterLayout);
    ao.denoise = pipeline("GtaoDenoise", ao.denoiseCS, ao.denoiseLayout);
    ao.denoiseLast = pipeline("GtaoDenoiseLast", ao.denoiseLastCS, ao.denoiseLayout);

    ao.sharedReady = ao.prefilter.IsValid() && ao.denoise.IsValid() && ao.denoiseLast.IsValid() &&
                     ao.mainLayout.IsValid() && ao.pointSampler.IsValid();
    if (!ao.sharedReady)
    {
        // Remembered, so a device that cannot build GTAO is not asked again
        // every frame; the scene is drawn without ambient occlusion.
        LOG_CAT_ERROR(Render, "GTAO: failed to create shaders, layouts or pipelines");
        ao.sharedFailed = true;
    }
    return ao.sharedReady;
}

/// The search pipeline of one level, made when the level is first used.
[[nodiscard]] Gfx::PipelineHandle EnsureLevel(DiligentBackendState& impl,
                                              Quality::AmbientOcclusionLevel level)
{
    auto& ao = impl.ambientOcclusion;
    const auto index = std::min<std::size_t>(static_cast<std::size_t>(level),
                                             kAmbientOcclusionLevelCount - 1u);
    if (ao.main[index].IsValid() || ao.mainFailed[index])
        return ao.main[index];

    auto& gfx = *impl.graphics;
    ao.mainCS[index] = CompileGtaoShader(
        gfx, "GTAO Main CS", LevelDefines(level), GtaoShaders::kMainEntry);
    if (ao.mainCS[index].IsValid())
        ao.main[index] = gfx.CreatePipeline(
            Gfx::MakeComputePipelineDesc("GtaoMain", ao.mainCS[index], ao.mainLayout));
    if (!ao.main[index].IsValid())
    {
        LOG_CAT_ERROR(Render, "GTAO: failed to create the search pipeline");
        ao.mainFailed[index] = true;
    }
    return ao.main[index];
}

void DestroySets(DiligentBackendState& impl) noexcept
{
    auto& ao = impl.ambientOcclusion;
    auto& gfx = *impl.graphics;
    for (auto& set : ao.denoiseInputs)
    {
        if (set.IsValid())
            gfx.DestroyBindingSet(set);
    }
    ao.denoiseInputs.clear();
    for (auto* set : {&ao.prefilterInputs, &ao.mainInputs})
    {
        if (set->IsValid())
            gfx.DestroyBindingSet(*set);
        *set = {};
    }
    ao.sceneDepth = {};
}

void ReleaseTargets(DiligentBackendState& impl) noexcept
{
    if (!impl.graphics)
        return;
    DestroySets(impl);
    auto& ao = impl.ambientOcclusion;
    auto& gfx = *impl.graphics;
    for (auto* texture : {&ao.depthMips, &ao.term, &ao.edges, &ao.scratch, &ao.visibility})
    {
        if (texture->IsValid())
            gfx.DestroyTexture(*texture);
        *texture = {};
    }
    ao.width = 0;
    ao.height = 0;
    ao.denoisePasses = 0;
}

[[nodiscard]] Gfx::TextureHandle CreateTarget(Gfx::IGraphicsBackend& gfx,
                                              const char* name,
                                              Gfx::ResourceFormat format,
                                              std::uint32_t width,
                                              std::uint32_t height,
                                              std::uint16_t mips = 1u)
{
    Gfx::TextureDesc desc{};
    desc.debugName = name;
    desc.width = width;
    desc.height = height;
    desc.mipLevels = mips;
    desc.format = format;
    desc.usage = Gfx::TextureUsageFlags::Storage | Gfx::TextureUsageFlags::Sampled;
    return gfx.CreateTexture(desc);
}

/// Textures at the search size. A second term exists only when more than
/// one blur runs, since the blurs take turns reading and writing.
[[nodiscard]] bool EnsureTargets(DiligentBackendState& impl,
                                 std::uint32_t width,
                                 std::uint32_t height,
                                 std::uint32_t denoisePasses)
{
    auto& ao = impl.ambientOcclusion;
    const bool needsScratch = denoisePasses > 1u;
    if (ao.visibility.IsValid() && ao.width == width && ao.height == height &&
        ao.scratch.IsValid() == needsScratch)
        return true;

    ReleaseTargets(impl);
    auto& gfx = *impl.graphics;
    ao.depthMips = CreateTarget(
        gfx, "GtaoDepthMips", Gfx::ResourceFormat::R32Float, width, height, kDepthMips);
    ao.term = CreateTarget(gfx, "GtaoTerm", Gfx::ResourceFormat::R8Uint, width, height);
    ao.edges = CreateTarget(gfx, "GtaoEdges", Gfx::ResourceFormat::R8Unorm, width, height);
    if (needsScratch)
        ao.scratch = CreateTarget(gfx, "GtaoScratch", Gfx::ResourceFormat::R8Uint, width, height);
    ao.visibility = CreateTarget(gfx, "GtaoVisibility", Gfx::ResourceFormat::R8Uint, width, height);

    const bool ok = ao.depthMips.IsValid() && ao.term.IsValid() && ao.edges.IsValid() &&
                    ao.scratch.IsValid() == needsScratch && ao.visibility.IsValid();
    if (!ok)
    {
        LOG_CAT_ERROR(Render, "GTAO: failed to create its textures");
        ReleaseTargets(impl);
        return false;
    }
    ao.width = width;
    ao.height = height;
    return true;
}

/// Binding sets over the current textures and `sceneDepth`, made again when
/// either changes.
[[nodiscard]] bool EnsureSets(DiligentBackendState& impl,
                              Gfx::TextureHandle sceneDepth,
                              std::uint32_t denoisePasses)
{
    auto& ao = impl.ambientOcclusion;
    const bool current = ao.prefilterInputs.IsValid() && ao.sceneDepth.index == sceneDepth.index &&
                         ao.sceneDepth.generation == sceneDepth.generation &&
                         ao.denoisePasses == denoisePasses;
    if (current)
        return true;

    DestroySets(impl);
    auto& gfx = *impl.graphics;

    auto prefilter = MakeSet(
        "GtaoPrefilterInputs", ao.prefilterLayout, sceneDepth, ao.pointSampler);
    for (std::uint32_t mip = 0; mip < kDepthMips; ++mip)
        AddTexture(
            prefilter, kPrefilterFirstMipSlot + mip, ao.depthMips, static_cast<std::uint16_t>(mip));
    ao.prefilterInputs = gfx.CreateBindingSet(prefilter);

    auto main = MakeSet("GtaoMainInputs", ao.mainLayout, ao.depthMips, ao.pointSampler);
    AddTexture(main, kMainTermSlot, ao.term);
    AddTexture(main, kMainEdgesSlot, ao.edges);
    ao.mainInputs = gfx.CreateBindingSet(main);

    // The blurs take turns between the term and the scratch texture; the
    // last one writes the visibility.
    bool ok = ao.prefilterInputs.IsValid() && ao.mainInputs.IsValid();
    Gfx::TextureHandle source = ao.term;
    for (std::uint32_t pass = 0; pass < denoisePasses && ok; ++pass)
    {
        const bool last = pass + 1u == denoisePasses;
        const Gfx::TextureHandle output = last ? ao.visibility
                                               : (source.index == ao.term.index ? ao.scratch
                                                                                : ao.term);
        auto denoise = MakeSet("GtaoDenoiseInputs", ao.denoiseLayout, source, ao.pointSampler);
        AddTexture(denoise, kDenoiseEdgesSlot, ao.edges);
        AddTexture(denoise, kDenoiseOutputSlot, output);
        ao.denoiseInputs.push_back(gfx.CreateBindingSet(denoise));
        ok = ao.denoiseInputs.back().IsValid();
        source = output;
    }
    if (!ok)
    {
        LOG_CAT_ERROR(Render, "GTAO: failed to create its binding sets");
        DestroySets(impl);
        return false;
    }
    ao.sceneDepth = sceneDepth;
    ao.denoisePasses = denoisePasses;
    return true;
}

[[nodiscard]] constexpr std::uint32_t Groups(std::uint32_t size, std::uint32_t perGroup) noexcept
{
    return (size + perGroup - 1u) / perGroup;
}

[[nodiscard]] bool Run(Gfx::GraphicsCommandList& commands,
                       Gfx::PipelineHandle pipeline,
                       Gfx::BindingSetHandle inputs,
                       const XeGTAO::GTAOConstants& constants,
                       std::uint32_t groupsX,
                       std::uint32_t groupsY)
{
    return commands.SetPipeline(pipeline) && commands.SetBindingSet(inputs) &&
           commands.SetConstants(kConstantsSlot, constants) &&
           commands.Dispatch(groupsX, groupsY, 1u);
}

} // namespace

bool PrepareAmbientOcclusion(DiligentBackendState& impl,
                             const Quality::AmbientOcclusionQuality& quality,
                             Gfx::GraphicsExtent sceneExtent,
                             AmbientOcclusionFrame& frame)
{
    frame = {};
    if (!quality.enabled || !impl.graphics || !impl.hdrTarget.depth.IsValid())
        return false;

    const std::uint32_t divisor = quality.halfResolution ? 2u : 1u;
    const std::uint32_t width = (sceneExtent.width + divisor - 1u) / divisor;
    const std::uint32_t height = (sceneExtent.height + divisor - 1u) / divisor;
    if (width < kMinExtent || height < kMinExtent)
        return false;

    if (!EnsureSharedResources(impl))
        return false;
    const auto main = EnsureLevel(impl, quality.level);
    if (!main.IsValid() || !EnsureTargets(impl, width, height, quality.denoisePasses) ||
        !EnsureSets(impl, impl.hdrTarget.depth, quality.denoisePasses))
        return false;

    frame.active = true;
    frame.main = main;
    frame.extent = {width, height};
    frame.scale = 1.0f / static_cast<float>(divisor);
    frame.quality = quality;
    return true;
}

void AddAmbientOcclusionPass(DiligentBackendState& impl,
                             const AmbientOcclusionFrame& frame,
                             RG::RGResourceId sceneDepth,
                             const ::SagaEngine::Math::Mat4& projection)
{
    // Our matrices are column-major and act on column vectors, which is the
    // same array as XeGTAO's row-major matrix acting on row vectors. The
    // noise index moves only under temporal anti-aliasing, which averages
    // it out.
    XeGTAO::GTAOSettings settings{};
    settings.QualityLevel = static_cast<int>(frame.quality.level);
    settings.DenoisePasses = static_cast<int>(frame.quality.denoisePasses);
    settings.Radius = frame.quality.radius;
    XeGTAO::GTAOConstants constants{};
    XeGTAO::GTAOUpdateConstants(constants,
                                static_cast<int>(frame.extent.width),
                                static_cast<int>(frame.extent.height),
                                settings,
                                projection.Data(),
                                true,
                                frame.noiseIndex);

    auto& graph = impl.frameGraph;
    const auto visibility = graph.ImportTexture("GtaoVisibility", impl.ambientOcclusion.visibility);
    graph.AddPass("AmbientOcclusion",
                  {{sceneDepth, RG::RGAccess::Read}},
                  {{visibility, RG::RGAccess::Write}},
                  [&ao = impl.ambientOcclusion,
                   &diagnostics = impl.currentFrameDiagnostics,
                   constants,
                   frame](RG::RGPassContext& context) {
                      SAGA_PROFILE_BLOCK("Render::AmbientOcclusion");
                      auto& commands = context.Commands();
                      const auto [width, height] = frame.extent;
                      if (!commands.BeginComputePass())
                          return;
                      bool ok = Run(commands,
                                    ao.prefilter,
                                    ao.prefilterInputs,
                                    constants,
                                    Groups(width, kGroupSize * 2u),
                                    Groups(height, kGroupSize * 2u));
                      ok = ok && Run(commands,
                                     frame.main,
                                     ao.mainInputs,
                                     constants,
                                     Groups(width, kGroupSize),
                                     Groups(height, kGroupSize));
                      for (std::size_t pass = 0; ok && pass < ao.denoiseInputs.size(); ++pass)
                      {
                          const bool last = pass + 1u == ao.denoiseInputs.size();
                          ok = Run(commands,
                                   last ? ao.denoiseLast : ao.denoise,
                                   ao.denoiseInputs[pass],
                                   constants,
                                   Groups(width, kGroupSize * 2u),
                                   Groups(height, kGroupSize));
                      }
                      if (commands.EndComputePass() && ok)
                      {
                          ++diagnostics.ambientOcclusionPassExecuted;
                          diagnostics.ambientOcclusionWidth = width;
                          diagnostics.ambientOcclusionHeight = height;
                      }
                  });
}

Gfx::TextureHandle AmbientOcclusionInput(const DiligentBackendState& impl) noexcept
{
    return impl.ambientOcclusion.visibility.IsValid() ? impl.ambientOcclusion.visibility
                                                      : impl.sceneDraws.ambientOcclusionFallback;
}

void DestroyAmbientOcclusionResources(DiligentBackendState& impl, bool everything) noexcept
{
    ReleaseTargets(impl);
    if (!everything)
        return;
    auto& ao = impl.ambientOcclusion;
    if (impl.graphics)
    {
        auto& gfx = *impl.graphics;
        for (const auto pipeline : ao.main)
        {
            if (pipeline.IsValid())
                gfx.DestroyPipeline(pipeline);
        }
        for (const auto pipeline : {ao.prefilter, ao.denoise, ao.denoiseLast})
        {
            if (pipeline.IsValid())
                gfx.DestroyPipeline(pipeline);
        }
        for (const auto shader : ao.mainCS)
        {
            if (shader.IsValid())
                gfx.DestroyShader(shader);
        }
        for (const auto shader : {ao.prefilterCS, ao.denoiseCS, ao.denoiseLastCS})
        {
            if (shader.IsValid())
                gfx.DestroyShader(shader);
        }
        for (const auto layout : {ao.prefilterLayout, ao.mainLayout, ao.denoiseLayout})
        {
            if (layout.IsValid())
                gfx.DestroyBindingLayout(layout);
        }
        if (ao.pointSampler.IsValid())
            gfx.DestroySampler(ao.pointSampler);
    }
    ao = {};
}

} // namespace SagaEngine::Render::Backend
