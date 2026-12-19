// SPDX-License-Identifier: MPL-2.0
/// @file DiligentBloomPass.cpp
/// @brief Bloom as one render graph pass before tone mapping: the HDR scene
///        is halved level by level and blurred back up, and the tone map
///        mixes the result into the frame before exposure.

#include "SagaEngine/Core/Profiling/ProfilerMacros.h"
#include "SagaEngine/Render/Backend/Diligent/DiligentRenderBackendPrivate.h"

#include <algorithm>
#include <string>

#include "DiligentBloomShaders.inl"

namespace SagaEngine::Render::Backend
{

namespace
{

// Binding slots. Each texture slot N has its sampler in N + 1, which the
// shaders read as SagaTextureN_sampler; the constants sit in slot 4.
constexpr std::uint32_t kSourceSlot = 0u;
constexpr std::uint32_t kLevelSlot = 2u;
constexpr std::uint32_t kConstantsSlot = 4u;

/// Mirrors cbuffer SagaConstants4 of the bloom shaders.
struct BloomConstants
{
    GpuFloat4 bloom{}; ///< xy texel size of the source, z 1 on the first halving
};

/// The source with its sampler, for the upsample also the level of the size
/// it writes, and the constants.
[[nodiscard]] Gfx::GraphicsBindingLayoutDesc MakeLayout(const char* name, bool upsample)
{
    Gfx::GraphicsBindingLayoutDesc layout{};
    layout.debugName = name;
    AddFragmentTextureSlot(layout, kSourceSlot);
    if (upsample)
        AddFragmentTextureSlot(layout, kLevelSlot);

    Gfx::GraphicsBindingLayoutSlot constants{};
    constants.slot = kConstantsSlot;
    constants.stableId = kConstantsSlot + 1u;
    constants.type = Gfx::GraphicsBindingType::InlineConstants;
    constants.stages = Gfx::kGraphicsShaderStageFragment;
    constants.frequency = Gfx::GraphicsBindingFrequency::Draw;
    constants.constantBytes = sizeof(BloomConstants);
    layout.slots.push_back(constants);
    return layout;
}

[[nodiscard]] Gfx::ShaderHandle CompilePixelShader(Gfx::IGraphicsBackend& gfx,
                                                   const char* name,
                                                   const char* identity,
                                                   const char* body)
{
    Gfx::ShaderDesc desc{};
    desc.debugName = name;
    desc.sourceIdentity = identity;
    desc.stage = Gfx::ShaderStage::Fragment;
    desc.source = std::string(BloomShaders::kCommon) + body;
    return gfx.CreateShader(desc);
}

[[nodiscard]] Gfx::PipelineHandle CreatePipeline(Gfx::IGraphicsBackend& gfx,
                                                 const char* name,
                                                 Gfx::ShaderHandle vs,
                                                 Gfx::ShaderHandle ps,
                                                 Gfx::BindingLayoutHandle layout)
{
    if (!vs.IsValid() || !ps.IsValid() || !layout.IsValid())
        return {};
    Gfx::PipelineDesc desc{};
    desc.debugName = name;
    desc.vertexShader = vs;
    desc.fragmentShader = ps;
    desc.colorFormat = Gfx::ResourceFormat::Rgba16Float;
    desc.depthFormat = Gfx::ResourceFormat::Unknown;
    desc.depthTest = false;
    desc.depthWrite = false;
    desc.cullMode = Gfx::CullMode::None;
    desc.bindingLayout = layout;
    return gfx.CreatePipeline(desc);
}

/// Shaders, layouts, the sampler and both pipelines. Made the first time
/// bloom runs.
[[nodiscard]] bool EnsureSharedResources(DiligentBackendState& impl)
{
    auto& bloom = impl.bloom;
    if (bloom.sharedReady)
        return true;
    if (bloom.sharedFailed)
        return false;

    auto& gfx = *impl.graphics;
    bloom.downsamplePS = CompilePixelShader(gfx,
                                            "Bloom Downsample PS",
                                            "SagaEngine/Render/BloomDownsample.ps",
                                            BloomShaders::kDownsamplePS);
    bloom.upsamplePS = CompilePixelShader(
        gfx, "Bloom Upsample PS", "SagaEngine/Render/BloomUpsample.ps", BloomShaders::kUpsamplePS);
    bloom.downsampleLayout = gfx.CreateBindingLayout(MakeLayout("BloomDownsampleLayout", false));
    bloom.upsampleLayout = gfx.CreateBindingLayout(MakeLayout("BloomUpsampleLayout", true));

    Gfx::SamplerDesc sampler{};
    sampler.debugName = "BloomSampler";
    bloom.sampler = gfx.CreateSampler(sampler);

    const auto vs = impl.toneMap.vertexShader;
    bloom.downsample = CreatePipeline(
        gfx, "BloomDownsample", vs, bloom.downsamplePS, bloom.downsampleLayout);
    bloom.upsample = CreatePipeline(
        gfx, "BloomUpsample", vs, bloom.upsamplePS, bloom.upsampleLayout);

    bloom.sharedReady = bloom.downsample.IsValid() && bloom.upsample.IsValid() &&
                        bloom.sampler.IsValid();
    if (!bloom.sharedReady)
    {
        // Remembered, so a device that cannot build bloom is not asked again
        // every frame; the frame is tone mapped without it.
        LOG_CAT_ERROR(Render, "Bloom: failed to create shaders, layouts or pipelines");
        bloom.sharedFailed = true;
    }
    return bloom.sharedReady;
}

void ReleaseTargets(DiligentBackendState& impl) noexcept
{
    auto& bloom = impl.bloom;
    if (impl.graphics)
    {
        auto& gfx = *impl.graphics;
        for (const auto* sets : {&bloom.downsampleInputs, &bloom.upsampleInputs})
        {
            for (const auto set : *sets)
            {
                if (set.IsValid())
                    gfx.DestroyBindingSet(set);
            }
        }
        for (const auto* textures : {&bloom.down, &bloom.up})
        {
            for (const auto texture : *textures)
            {
                if (texture.IsValid())
                    gfx.DestroyTexture(texture);
            }
        }
    }
    bloom.down.clear();
    bloom.up.clear();
    bloom.extents.clear();
    bloom.downsampleInputs.clear();
    bloom.upsampleInputs.clear();
    bloom.sceneColor = {};
    bloom.sceneWidth = 0;
    bloom.sceneHeight = 0;
}

[[nodiscard]] Gfx::TextureHandle CreateLevel(Gfx::IGraphicsBackend& gfx,
                                             const std::string& name,
                                             Gfx::GraphicsExtent extent)
{
    Gfx::TextureDesc desc{};
    desc.debugName = name;
    desc.width = extent.width;
    desc.height = extent.height;
    desc.format = Gfx::ResourceFormat::Rgba16Float;
    desc.usage = Gfx::TextureUsageFlags::RenderTarget | Gfx::TextureUsageFlags::Sampled;
    return gfx.CreateTexture(desc);
}

/// Levels for a scene of this size, and the sets that read them. Each level
/// is a texture of its own, so a pass never reads the texture it writes.
[[nodiscard]] bool EnsureTargets(DiligentBackendState& impl, std::uint32_t levels)
{
    auto& bloom = impl.bloom;
    const auto& scene = impl.hdrTarget;
    const bool current = bloom.down.size() == levels && bloom.sceneWidth == scene.width &&
                         bloom.sceneHeight == scene.height &&
                         bloom.sceneColor.index == scene.color.index &&
                         bloom.sceneColor.generation == scene.color.generation;
    if (current)
        return true;
    ReleaseTargets(impl);

    auto& gfx = *impl.graphics;
    Gfx::GraphicsExtent extent{scene.width, scene.height};
    bool ok = true;
    for (std::uint32_t level = 0; ok && level < levels; ++level)
    {
        extent = {std::max(extent.width / 2u, 1u), std::max(extent.height / 2u, 1u)};
        bloom.extents.push_back(extent);
        bloom.down.push_back(CreateLevel(gfx, "BloomDown" + std::to_string(level), extent));
        ok = bloom.down.back().IsValid();
        // The smallest level has nothing below it to add.
        if (ok && level + 1u < levels)
        {
            bloom.up.push_back(CreateLevel(gfx, "BloomUp" + std::to_string(level), extent));
            ok = bloom.up.back().IsValid();
        }
    }

    for (std::uint32_t level = 0; ok && level < levels; ++level)
    {
        Gfx::GraphicsBindingSetDesc down{};
        down.debugName = "BloomDownsampleInputs";
        down.layout = bloom.downsampleLayout;
        AddFragmentTextureRefs(
            down, kSourceSlot, level == 0u ? scene.color : bloom.down[level - 1u], bloom.sampler);
        bloom.downsampleInputs.push_back(gfx.CreateBindingSet(down));
        ok = bloom.downsampleInputs.back().IsValid();
    }
    // Up level i adds down level i to the doubled level below it: the
    // smallest down level, or the up level below.
    for (std::uint32_t level = 0; ok && level + 1u < levels; ++level)
    {
        Gfx::GraphicsBindingSetDesc up{};
        up.debugName = "BloomUpsampleInputs";
        up.layout = bloom.upsampleLayout;
        const bool belowIsSmallest = level + 2u == levels;
        AddFragmentTextureRefs(up,
                               kSourceSlot,
                               belowIsSmallest ? bloom.down[level + 1u] : bloom.up[level + 1u],
                               bloom.sampler);
        AddFragmentTextureRefs(up, kLevelSlot, bloom.down[level], bloom.sampler);
        bloom.upsampleInputs.push_back(gfx.CreateBindingSet(up));
        ok = bloom.upsampleInputs.back().IsValid();
    }
    if (!ok)
    {
        LOG_CAT_ERROR(Render, "Bloom: failed to create its levels");
        ReleaseTargets(impl);
        return false;
    }
    bloom.sceneColor = scene.color;
    bloom.sceneWidth = scene.width;
    bloom.sceneHeight = scene.height;
    return true;
}

[[nodiscard]] GpuFloat4 TexelSize(Gfx::GraphicsExtent extent, bool firstHalving) noexcept
{
    return {1.0f / static_cast<float>(extent.width),
            1.0f / static_cast<float>(extent.height),
            firstHalving ? 1.0f : 0.0f,
            0.0f};
}

/// Draws one fullscreen bloom step into `target`.
[[nodiscard]] bool DrawStep(Gfx::GraphicsCommandList& commands,
                            Gfx::TextureHandle target,
                            Gfx::GraphicsExtent extent,
                            Gfx::PipelineHandle pipeline,
                            Gfx::BindingSetHandle inputs,
                            const BloomConstants& constants)
{
    Gfx::GraphicsRenderPassDesc pass{};
    pass.colorCount = 1u;
    pass.colors[0].target = target;
    pass.colors[0].load = Gfx::GraphicsLoadOp::DontCare;

    Gfx::GraphicsViewport viewport{};
    viewport.width = static_cast<float>(extent.width);
    viewport.height = static_cast<float>(extent.height);
    return commands.BeginRenderPass(pass) && commands.SetViewport(viewport) &&
           commands.SetPipeline(pipeline) && commands.SetBindingSet(inputs) &&
           commands.SetConstants(kConstantsSlot, constants) && commands.Draw({3u, 1u, 0u, 0u}) &&
           commands.EndRenderPass();
}

} // namespace

BloomFrame AddBloomPass(DiligentBackendState& impl, const Scene::PostProcessData& post)
{
    const auto& quality = impl.quality.applied.bloom;
    if (!quality.enabled || !(post.bloomIntensity > 0.0f) || !impl.graphics ||
        !impl.hdrTarget.color.IsValid() || !EnsureSharedResources(impl) ||
        !EnsureTargets(impl, quality.levels))
        return {};

    const auto& bloom = impl.bloom;
    const auto levels = static_cast<std::uint32_t>(bloom.down.size());
    const auto result = levels > 1u ? bloom.up.front() : bloom.down.front();

    auto& graph = impl.frameGraph;
    const auto scene = graph.ImportTexture("HdrSceneColor", impl.hdrTarget.color);
    const auto output = graph.ImportTexture("Bloom", result);
    graph.AddPass(
        "Bloom",
        {{scene, RG::RGAccess::Read}},
        {{output, RG::RGAccess::Write}},
        [&bloom, &diagnostics = impl.currentFrameDiagnostics, levels](RG::RGPassContext& context) {
            SAGA_PROFILE_BLOCK("Render::BloomPass");
            auto& commands = context.Commands();
            const Gfx::GraphicsExtent sceneExtent{bloom.sceneWidth, bloom.sceneHeight};
            bool ok = true;
            for (std::uint32_t level = 0; ok && level < levels; ++level)
            {
                BloomConstants constants{};
                constants.bloom = TexelSize(level == 0u ? sceneExtent : bloom.extents[level - 1u],
                                            level == 0u);
                ok = DrawStep(commands,
                              bloom.down[level],
                              bloom.extents[level],
                              bloom.downsample,
                              bloom.downsampleInputs[level],
                              constants);
            }
            for (std::uint32_t level = levels - 1u; ok && level-- > 0u;)
            {
                BloomConstants constants{};
                constants.bloom = TexelSize(bloom.extents[level + 1u], false);
                ok = DrawStep(commands,
                              bloom.up[level],
                              bloom.extents[level],
                              bloom.upsample,
                              bloom.upsampleInputs[level],
                              constants);
            }
            if (ok)
            {
                ++diagnostics.bloomPassExecuted;
                diagnostics.bloomLevels = levels;
            }
        });
    return {result, levels};
}

void DestroyBloomResources(DiligentBackendState& impl, bool everything) noexcept
{
    ReleaseTargets(impl);
    if (!everything)
        return;
    auto& bloom = impl.bloom;
    if (impl.graphics)
    {
        auto& gfx = *impl.graphics;
        for (const auto pipeline : {bloom.downsample, bloom.upsample})
        {
            if (pipeline.IsValid())
                gfx.DestroyPipeline(pipeline);
        }
        for (const auto layout : {bloom.downsampleLayout, bloom.upsampleLayout})
        {
            if (layout.IsValid())
                gfx.DestroyBindingLayout(layout);
        }
        for (const auto shader : {bloom.downsamplePS, bloom.upsamplePS})
        {
            if (shader.IsValid())
                gfx.DestroyShader(shader);
        }
        if (bloom.sampler.IsValid())
            gfx.DestroySampler(bloom.sampler);
    }
    bloom = {};
}

} // namespace SagaEngine::Render::Backend
