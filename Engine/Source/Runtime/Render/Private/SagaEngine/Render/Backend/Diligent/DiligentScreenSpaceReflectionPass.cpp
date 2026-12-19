// SPDX-License-Identifier: MPL-2.0
/// @file DiligentScreenSpaceReflectionPass.cpp
/// @brief Screen-space reflections as one render graph pass after the sky:
///        it builds a pyramid of the nearest depth, copies the lit scene with
///        its mips, traces one ray per pixel through the pyramid and swaps
///        the ambient reflection the opaque draws added for the traced one.

#include "SagaEngine/Core/Profiling/ProfilerMacros.h"
#include "SagaEngine/Render/Backend/Diligent/DiligentRenderBackendPrivate.h"

#include <algorithm>
#include <string>

#include "DiligentScreenSpaceReflectionShaders.inl"

namespace SagaEngine::Render::Backend
{

namespace
{

// Slots of the pyramid's compute layouts.
constexpr std::uint32_t kConstantsSlot = 0u;
constexpr std::uint32_t kDepthSlot = 1u;
constexpr std::uint32_t kBelowSlot = 2u;
constexpr std::uint32_t kWrittenSlot = 3u;
// Slots of the trace: the pyramid, the normals, the weight and the scene
// copy with its sampler in the next slot.
constexpr std::uint32_t kPyramidSlot = 1u;
constexpr std::uint32_t kNormalSlot = 2u;
constexpr std::uint32_t kWeightSlot = 3u;
constexpr std::uint32_t kSceneSlot = 4u;
// Slots of the composite: the scene copy, the trace with its sampler in the
// next slot, the weight and the ambient reflection.
constexpr std::uint32_t kCopySlot = 0u;
constexpr std::uint32_t kTracedSlot = 1u;
constexpr std::uint32_t kAmbientSlot = 4u;

/// The coarsest pyramid mip a ray steps through, and the most mips of the
/// scene copy.
constexpr std::uint32_t kCoarsestMip = 7u;
constexpr std::uint32_t kSceneMips = 7u;
/// Longest ray in metres, and the roughness above which nothing is traced.
constexpr float kLongestRay = 100.0f;
constexpr float kRoughest = 0.6f;

/// Mirrors cbuffer SagaConstants0 of the pyramid shaders.
struct PyramidConstants
{
    GpuFloat4 size{};
};

/// Mirrors cbuffer SagaConstants0 of the trace shader.
struct TraceConstants
{
    GpuFloat4x4 proj{};
    GpuFloat4x4 invProj{};
    GpuFloat4x4 view{};
    GpuFloat4 size{};
    GpuFloat4 trace{};
    GpuFloat4 scene{};
};

void Store(GpuFloat4x4& dst, const ::SagaEngine::Math::Mat4& src) noexcept
{
    std::copy(src.Data(), src.Data() + 16, dst.m);
}

[[nodiscard]] constexpr std::uint32_t Groups(std::uint32_t size) noexcept
{
    return (size + 7u) / 8u;
}

[[nodiscard]] Gfx::ShaderHandle Compile(Gfx::IGraphicsBackend& gfx,
                                        const char* name,
                                        Gfx::ShaderStage stage,
                                        std::string source)
{
    Gfx::ShaderDesc desc{};
    desc.debugName = name;
    desc.sourceIdentity = std::string("SagaEngine/Render/") + name;
    desc.stage = stage;
    desc.source = std::move(source);
    return gfx.CreateShader(desc);
}

void AddSlot(Gfx::GraphicsBindingLayoutDesc& layout,
             std::uint32_t slot,
             Gfx::GraphicsBindingType type,
             Gfx::GraphicsShaderStageFlags stages,
             std::uint32_t constantBytes = 0u)
{
    Gfx::GraphicsBindingLayoutSlot entry{};
    entry.slot = slot;
    entry.stableId = slot + 1u;
    entry.type = type;
    entry.stages = stages;
    entry.frequency = Gfx::GraphicsBindingFrequency::Pass;
    entry.constantBytes = constantBytes;
    layout.slots.push_back(entry);
}

void AddTexture(Gfx::GraphicsBindingSetDesc& desc,
                std::uint32_t slot,
                Gfx::TextureHandle texture,
                std::uint16_t mip = 0u)
{
    Gfx::GraphicsBindingResourceRef ref{};
    ref.slot = slot;
    ref.stableId = slot + 1u;
    ref.kind = Gfx::GraphicsResourceKind::Texture;
    ref.handle = texture;
    ref.mipLevel = mip;
    desc.resources.push_back(ref);
}

[[nodiscard]] Gfx::GraphicsBindingLayoutDesc PyramidLayout(const char* name, bool fromDepth)
{
    constexpr auto compute = Gfx::kGraphicsShaderStageCompute;
    Gfx::GraphicsBindingLayoutDesc layout{};
    layout.debugName = name;
    AddSlot(layout,
            kConstantsSlot,
            Gfx::GraphicsBindingType::InlineConstants,
            compute,
            sizeof(PyramidConstants));
    if (fromDepth)
    {
        AddSlot(layout, kDepthSlot, Gfx::GraphicsBindingType::SampledTexture, compute);
        AddSlot(layout, kBelowSlot, Gfx::GraphicsBindingType::StorageTexture, compute);
    }
    else
    {
        AddSlot(layout, kBelowSlot, Gfx::GraphicsBindingType::StorageTexture, compute);
        AddSlot(layout, kWrittenSlot, Gfx::GraphicsBindingType::StorageTexture, compute);
    }
    return layout;
}

[[nodiscard]] Gfx::GraphicsBindingLayoutDesc CopyLayout()
{
    Gfx::GraphicsBindingLayoutDesc layout{};
    layout.debugName = "ReflectionCopyLayout";
    AddSlot(layout,
            kCopySlot,
            Gfx::GraphicsBindingType::SampledTexture,
            Gfx::kGraphicsShaderStageFragment);
    return layout;
}

[[nodiscard]] Gfx::GraphicsBindingLayoutDesc TraceLayout()
{
    constexpr auto fragment = Gfx::kGraphicsShaderStageFragment;
    Gfx::GraphicsBindingLayoutDesc layout{};
    layout.debugName = "ReflectionTraceLayout";
    AddSlot(layout,
            kConstantsSlot,
            Gfx::GraphicsBindingType::InlineConstants,
            fragment,
            sizeof(TraceConstants));
    for (const auto slot : {kPyramidSlot, kNormalSlot, kWeightSlot})
        AddSlot(layout, slot, Gfx::GraphicsBindingType::SampledTexture, fragment);
    AddFragmentTextureSlot(layout, kSceneSlot);
    return layout;
}

[[nodiscard]] Gfx::GraphicsBindingLayoutDesc CompositeLayout()
{
    constexpr auto fragment = Gfx::kGraphicsShaderStageFragment;
    Gfx::GraphicsBindingLayoutDesc layout{};
    layout.debugName = "ReflectionCompositeLayout";
    AddSlot(layout, kCopySlot, Gfx::GraphicsBindingType::SampledTexture, fragment);
    AddFragmentTextureSlot(layout, kTracedSlot);
    for (const auto slot : {kWeightSlot, kAmbientSlot})
        AddSlot(layout, slot, Gfx::GraphicsBindingType::SampledTexture, fragment);
    return layout;
}

[[nodiscard]] Gfx::PipelineHandle CreateFullscreenPipeline(DiligentBackendState& impl,
                                                           const char* name,
                                                           Gfx::ShaderHandle pixelShader,
                                                           Gfx::BindingLayoutHandle layout)
{
    if (!pixelShader.IsValid() || !layout.IsValid())
        return {};
    Gfx::PipelineDesc desc{};
    desc.debugName = name;
    desc.vertexShader = impl.toneMap.vertexShader;
    desc.fragmentShader = pixelShader;
    desc.colorFormat = Gfx::ResourceFormat::Rgba16Float;
    desc.depthFormat = Gfx::ResourceFormat::Unknown;
    desc.depthTest = false;
    desc.depthWrite = false;
    desc.cullMode = Gfx::CullMode::None;
    desc.bindingLayout = layout;
    return impl.graphics->CreatePipeline(desc);
}

[[nodiscard]] Gfx::PipelineHandle CreateComputePipeline(Gfx::IGraphicsBackend& gfx,
                                                        const char* name,
                                                        Gfx::ShaderHandle shader,
                                                        Gfx::BindingLayoutHandle layout)
{
    if (!shader.IsValid() || !layout.IsValid())
        return {};
    return gfx.CreatePipeline(Gfx::MakeComputePipelineDesc(name, shader, layout));
}

/// Shaders, layouts, the sampler and the pipelines. Made the first time
/// the reflections run.
[[nodiscard]] bool EnsureSharedResources(DiligentBackendState& impl)
{
    auto& ssr = impl.screenSpaceReflections;
    if (ssr.sharedReady)
        return true;
    if (ssr.sharedFailed)
        return false;

    namespace Shaders = ScreenSpaceReflectionShaders;
    auto& gfx = *impl.graphics;
    const std::string fullscreen = Shaders::kFullscreenInput;
    ssr.pyramidCopyCS = Compile(
        gfx, "ReflectionPyramidCopy.cs", Gfx::ShaderStage::Compute, Shaders::kHiZCopyCS);
    ssr.pyramidDownCS = Compile(
        gfx, "ReflectionPyramidDown.cs", Gfx::ShaderStage::Compute, Shaders::kHiZDownCS);
    ssr.copyPS = Compile(
        gfx, "ReflectionCopy.ps", Gfx::ShaderStage::Fragment, fullscreen + Shaders::kCopyPS);
    ssr.tracePS = Compile(
        gfx, "ReflectionTrace.ps", Gfx::ShaderStage::Fragment, fullscreen + Shaders::kTracePS);
    ssr.compositePS = Compile(gfx,
                              "ReflectionComposite.ps",
                              Gfx::ShaderStage::Fragment,
                              fullscreen + Shaders::kCompositePS);

    ssr.pyramidCopyLayout = gfx.CreateBindingLayout(
        PyramidLayout("ReflectionPyramidCopyLayout", true));
    ssr.pyramidDownLayout = gfx.CreateBindingLayout(
        PyramidLayout("ReflectionPyramidDownLayout", false));
    ssr.copyLayout = gfx.CreateBindingLayout(CopyLayout());
    ssr.traceLayout = gfx.CreateBindingLayout(TraceLayout());
    ssr.compositeLayout = gfx.CreateBindingLayout(CompositeLayout());

    Gfx::SamplerDesc sampler{};
    sampler.debugName = "ReflectionSampler";
    ssr.sampler = gfx.CreateSampler(sampler);

    ssr.pyramidCopy = CreateComputePipeline(
        gfx, "ReflectionPyramidCopy", ssr.pyramidCopyCS, ssr.pyramidCopyLayout);
    ssr.pyramidDown = CreateComputePipeline(
        gfx, "ReflectionPyramidDown", ssr.pyramidDownCS, ssr.pyramidDownLayout);
    ssr.copy = CreateFullscreenPipeline(impl, "ReflectionCopy", ssr.copyPS, ssr.copyLayout);
    ssr.trace = CreateFullscreenPipeline(impl, "ReflectionTrace", ssr.tracePS, ssr.traceLayout);
    ssr.composite = CreateFullscreenPipeline(
        impl, "ReflectionComposite", ssr.compositePS, ssr.compositeLayout);

    ssr.sharedReady = ssr.pyramidCopy.IsValid() && ssr.pyramidDown.IsValid() &&
                      ssr.copy.IsValid() && ssr.trace.IsValid() && ssr.composite.IsValid() &&
                      ssr.sampler.IsValid();
    if (!ssr.sharedReady)
    {
        // Remembered, so a device that cannot build them is not asked again
        // every frame; the frame keeps the reflections of the sky and probe.
        LOG_CAT_ERROR(Render, "Screen-space reflections: failed to create shaders or pipelines");
        ssr.sharedFailed = true;
    }
    return ssr.sharedReady;
}

void ReleaseTargets(DiligentBackendState& impl) noexcept
{
    auto& ssr = impl.screenSpaceReflections;
    if (impl.graphics)
    {
        auto& gfx = *impl.graphics;
        for (const auto set : ssr.pyramidDownInputs)
        {
            if (set.IsValid())
                gfx.DestroyBindingSet(set);
        }
        for (const auto set :
             {ssr.pyramidCopyInputs, ssr.copyInputs, ssr.traceInputs, ssr.compositeInputs})
        {
            if (set.IsValid())
                gfx.DestroyBindingSet(set);
        }
        for (const auto texture : {ssr.pyramid, ssr.sceneCopy, ssr.traced})
        {
            if (texture.IsValid())
                gfx.DestroyTexture(texture);
        }
    }
    ssr.pyramidDownInputs.clear();
    ssr.pyramidExtents.clear();
    ssr.pyramidCopyInputs = {};
    ssr.copyInputs = {};
    ssr.traceInputs = {};
    ssr.compositeInputs = {};
    ssr.pyramid = {};
    ssr.sceneCopy = {};
    ssr.traced = {};
    ssr.sceneMips = 0;
    ssr.width = 0;
    ssr.height = 0;
    ssr.traceWidth = 0;
    ssr.traceHeight = 0;
    ssr.sceneColor = {};
}

[[nodiscard]] Gfx::TextureHandle CreateTarget(Gfx::IGraphicsBackend& gfx,
                                              const char* name,
                                              Gfx::ResourceFormat format,
                                              Gfx::TextureUsageFlags usage,
                                              std::uint32_t width,
                                              std::uint32_t height,
                                              std::uint32_t mips)
{
    Gfx::TextureDesc desc{};
    desc.debugName = name;
    desc.width = width;
    desc.height = height;
    desc.mipLevels = static_cast<std::uint16_t>(mips);
    desc.format = format;
    desc.usage = usage;
    return gfx.CreateTexture(desc);
}

/// Mips of a chain from `width` x `height` down to 1 x 1, at most `most`.
[[nodiscard]] std::uint32_t MipCount(std::uint32_t width, std::uint32_t height, std::uint32_t most)
{
    std::uint32_t mips = 1u;
    while (mips < most && (width > 1u || height > 1u))
    {
        width = std::max(width / 2u, 1u);
        height = std::max(height / 2u, 1u);
        ++mips;
    }
    return mips;
}

/// The pyramid, the scene copy and the trace for the scene's size, and the
/// sets that read them and the scene.
[[nodiscard]] bool EnsureTargets(DiligentBackendState& impl, bool halfResolution)
{
    auto& ssr = impl.screenSpaceReflections;
    const auto& scene = impl.hdrTarget;
    const std::uint32_t divisor = halfResolution ? 2u : 1u;
    const std::uint32_t traceWidth = (scene.width + divisor - 1u) / divisor;
    const std::uint32_t traceHeight = (scene.height + divisor - 1u) / divisor;
    const bool sameScene = ssr.sceneColor.index == scene.color.index &&
                           ssr.sceneColor.generation == scene.color.generation;
    if (ssr.traced.IsValid() && sameScene && ssr.width == scene.width &&
        ssr.height == scene.height && ssr.traceWidth == traceWidth &&
        ssr.traceHeight == traceHeight)
        return true;

    ReleaseTargets(impl);
    auto& gfx = *impl.graphics;
    const auto storage = Gfx::TextureUsageFlags::Storage | Gfx::TextureUsageFlags::Sampled;
    const auto target = Gfx::TextureUsageFlags::RenderTarget | Gfx::TextureUsageFlags::Sampled;
    const std::uint32_t pyramidMips = MipCount(scene.width, scene.height, kCoarsestMip + 1u);
    ssr.sceneMips = MipCount(scene.width, scene.height, kSceneMips);
    ssr.pyramid = CreateTarget(gfx,
                               "ReflectionDepthPyramid",
                               Gfx::ResourceFormat::R32Float,
                               storage,
                               scene.width,
                               scene.height,
                               pyramidMips);
    ssr.sceneCopy = CreateTarget(gfx,
                                 "ReflectionSceneCopy",
                                 Gfx::ResourceFormat::Rgba16Float,
                                 target,
                                 scene.width,
                                 scene.height,
                                 ssr.sceneMips);
    ssr.traced = CreateTarget(gfx,
                              "ReflectionTraced",
                              Gfx::ResourceFormat::Rgba16Float,
                              target,
                              traceWidth,
                              traceHeight,
                              1u);
    bool ok = ssr.pyramid.IsValid() && ssr.sceneCopy.IsValid() && ssr.traced.IsValid();

    std::uint32_t width = scene.width;
    std::uint32_t height = scene.height;
    ssr.pyramidExtents.push_back({width, height});
    if (ok)
    {
        Gfx::GraphicsBindingSetDesc copyDepth{};
        copyDepth.debugName = "ReflectionPyramidCopyInputs";
        copyDepth.layout = ssr.pyramidCopyLayout;
        AddTexture(copyDepth, kDepthSlot, scene.depth);
        AddTexture(copyDepth, kBelowSlot, ssr.pyramid, 0u);
        ssr.pyramidCopyInputs = gfx.CreateBindingSet(copyDepth);
        ok = ssr.pyramidCopyInputs.IsValid();
    }
    for (std::uint32_t mip = 1u; ok && mip < pyramidMips; ++mip)
    {
        width = std::max(width / 2u, 1u);
        height = std::max(height / 2u, 1u);
        ssr.pyramidExtents.push_back({width, height});
        Gfx::GraphicsBindingSetDesc down{};
        down.debugName = "ReflectionPyramidDownInputs";
        down.layout = ssr.pyramidDownLayout;
        AddTexture(down, kBelowSlot, ssr.pyramid, static_cast<std::uint16_t>(mip - 1u));
        AddTexture(down, kWrittenSlot, ssr.pyramid, static_cast<std::uint16_t>(mip));
        ssr.pyramidDownInputs.push_back(gfx.CreateBindingSet(down));
        ok = ssr.pyramidDownInputs.back().IsValid();
    }
    if (ok)
    {
        Gfx::GraphicsBindingSetDesc copy{};
        copy.debugName = "ReflectionCopyInputs";
        copy.layout = ssr.copyLayout;
        AddTexture(copy, kCopySlot, scene.color);
        ssr.copyInputs = gfx.CreateBindingSet(copy);

        Gfx::GraphicsBindingSetDesc trace{};
        trace.debugName = "ReflectionTraceInputs";
        trace.layout = ssr.traceLayout;
        AddTexture(trace, kPyramidSlot, ssr.pyramid);
        AddTexture(trace, kNormalSlot, scene.normalRoughness);
        AddTexture(trace, kWeightSlot, scene.reflectionWeight);
        AddFragmentTextureRefs(trace, kSceneSlot, ssr.sceneCopy, ssr.sampler);
        ssr.traceInputs = gfx.CreateBindingSet(trace);

        Gfx::GraphicsBindingSetDesc composite{};
        composite.debugName = "ReflectionCompositeInputs";
        composite.layout = ssr.compositeLayout;
        AddTexture(composite, kCopySlot, ssr.sceneCopy);
        AddFragmentTextureRefs(composite, kTracedSlot, ssr.traced, ssr.sampler);
        AddTexture(composite, kWeightSlot, scene.reflectionWeight);
        AddTexture(composite, kAmbientSlot, scene.ambientReflection);
        ssr.compositeInputs = gfx.CreateBindingSet(composite);
        ok = ssr.copyInputs.IsValid() && ssr.traceInputs.IsValid() && ssr.compositeInputs.IsValid();
    }
    if (!ok)
    {
        LOG_CAT_ERROR(Render, "Screen-space reflections: failed to create targets or sets");
        ReleaseTargets(impl);
        return false;
    }
    ssr.width = scene.width;
    ssr.height = scene.height;
    ssr.traceWidth = traceWidth;
    ssr.traceHeight = traceHeight;
    ssr.sceneColor = scene.color;
    return true;
}

/// Draws one fullscreen triangle into `target` at `extent`.
[[nodiscard]] bool DrawFullscreen(Gfx::GraphicsCommandList& commands,
                                  Gfx::TextureHandle target,
                                  Gfx::GraphicsExtent extent,
                                  Gfx::PipelineHandle pipeline,
                                  Gfx::BindingSetHandle inputs,
                                  const TraceConstants* constants = nullptr)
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
           (!constants || commands.SetConstants(kConstantsSlot, *constants)) &&
           commands.Draw({3u, 1u, 0u, 0u}) && commands.EndRenderPass();
}

[[nodiscard]] TraceConstants MakeTraceConstants(
    const DiligentBackendState& impl,
    const Scene::Camera& camera,
    const Quality::ScreenSpaceReflectionQuality& quality)
{
    const auto& ssr = impl.screenSpaceReflections;
    TraceConstants constants{};
    Store(constants.proj, camera.projection);
    ::SagaEngine::Math::Mat4 invProj;
    if (!camera.projection.InverseChecked(invProj))
        invProj = ::SagaEngine::Math::Mat4::Identity();
    Store(constants.invProj, invProj);
    Store(constants.view, camera.view);
    constants.size = {static_cast<float>(ssr.width),
                      static_cast<float>(ssr.height),
                      static_cast<float>(ssr.traceWidth),
                      static_cast<float>(ssr.traceHeight)};
    constants.trace = {static_cast<float>(quality.steps),
                       static_cast<float>(ssr.pyramidExtents.size() - 1u),
                       kLongestRay,
                       kRoughest};
    constants.scene = {
        static_cast<float>(ssr.sceneMips - 1u), quality.halfResolution ? 2.0f : 1.0f, 0.0f, 0.0f};
    return constants;
}

} // namespace

bool AddScreenSpaceReflectionPass(DiligentBackendState& impl,
                                    const Scene::Camera& camera,
                                    const ScreenSpaceReflectionInputs& inputs)
{
    const auto& quality = impl.quality.applied.screenSpaceReflections;
    if (!quality.enabled || !impl.graphics || !impl.hdrTarget.normalRoughness.IsValid() ||
        !EnsureSharedResources(impl) || !EnsureTargets(impl, quality.halfResolution))
        return false;

    const auto constants = MakeTraceConstants(impl, camera, quality);
    auto& graph = impl.frameGraph;
    auto& ssr = impl.screenSpaceReflections;
    const auto pyramid = graph.ImportTexture("ReflectionDepthPyramid", ssr.pyramid);
    const auto sceneCopy = graph.ImportTexture("ReflectionSceneCopy", ssr.sceneCopy);
    const auto traced = graph.ImportTexture("ReflectionTraced", ssr.traced);

    // One pass from the depth to the composite: the scene colour was written
    // by the opaque draws and, like the sky, this pass draws over it. Passes
    // that only draw over the colour keep the order they were added in, so
    // the transparent draws come after the composite.
    graph.AddPass(
        "ScreenSpaceReflections",
        {{inputs.color, RG::RGAccess::ReadWrite},
         {inputs.depth, RG::RGAccess::Read},
         {inputs.normalRoughness, RG::RGAccess::Read},
         {inputs.reflectionWeight, RG::RGAccess::Read},
         {inputs.ambientReflection, RG::RGAccess::Read}},
        {{pyramid, RG::RGAccess::Write},
         {sceneCopy, RG::RGAccess::Write},
         {traced, RG::RGAccess::Write}},
        [&ssr, &diagnostics = impl.currentFrameDiagnostics, constants, color = inputs.color](
            RG::RGPassContext& context) {
            SAGA_PROFILE_BLOCK("Render::ScreenSpaceReflections");
            auto& commands = context.Commands();
            if (!commands.BeginComputePass())
                return;
            const auto& top = ssr.pyramidExtents.front();
            bool ok = commands.SetPipeline(ssr.pyramidCopy) &&
                      commands.SetBindingSet(ssr.pyramidCopyInputs) &&
                      commands.SetConstants(kConstantsSlot,
                                            PyramidConstants{{static_cast<float>(top.width),
                                                              static_cast<float>(top.height),
                                                              0.0f,
                                                              0.0f}}) &&
                      commands.Dispatch(Groups(top.width), Groups(top.height), 1u);
            for (std::size_t mip = 1u; ok && mip < ssr.pyramidExtents.size(); ++mip)
            {
                const auto& below = ssr.pyramidExtents[mip - 1u];
                const auto& size = ssr.pyramidExtents[mip];
                ok = commands.SetPipeline(ssr.pyramidDown) &&
                     commands.SetBindingSet(ssr.pyramidDownInputs[mip - 1u]) &&
                     commands.SetConstants(kConstantsSlot,
                                           PyramidConstants{{static_cast<float>(below.width),
                                                             static_cast<float>(below.height),
                                                             static_cast<float>(size.width),
                                                             static_cast<float>(size.height)}}) &&
                     commands.Dispatch(Groups(size.width), Groups(size.height), 1u);
            }
            ok = commands.EndComputePass() && ok;

            const Gfx::GraphicsExtent scene{ssr.width, ssr.height};
            ok = ok && DrawFullscreen(commands, ssr.sceneCopy, scene, ssr.copy, ssr.copyInputs) &&
                 commands.GenerateMips(ssr.sceneCopy);
            ok = ok && DrawFullscreen(commands,
                                      ssr.traced,
                                      {ssr.traceWidth, ssr.traceHeight},
                                      ssr.trace,
                                      ssr.traceInputs,
                                      &constants);
            ok = ok &&
                 DrawFullscreen(
                     commands, context.Texture(color), scene, ssr.composite, ssr.compositeInputs);
            if (ok)
            {
                ++diagnostics.screenSpaceReflectionPassExecuted;
                diagnostics.screenSpaceReflectionWidth = ssr.traceWidth;
                diagnostics.screenSpaceReflectionHeight = ssr.traceHeight;
            }
        });
    return true;
}

void DestroyScreenSpaceReflectionResources(DiligentBackendState& impl, bool everything) noexcept
{
    ReleaseTargets(impl);
    if (!everything)
        return;
    auto& ssr = impl.screenSpaceReflections;
    if (impl.graphics)
    {
        auto& gfx = *impl.graphics;
        for (const auto pipeline :
             {ssr.pyramidCopy, ssr.pyramidDown, ssr.copy, ssr.trace, ssr.composite})
        {
            if (pipeline.IsValid())
                gfx.DestroyPipeline(pipeline);
        }
        for (const auto layout : {ssr.pyramidCopyLayout,
                                  ssr.pyramidDownLayout,
                                  ssr.copyLayout,
                                  ssr.traceLayout,
                                  ssr.compositeLayout})
        {
            if (layout.IsValid())
                gfx.DestroyBindingLayout(layout);
        }
        for (const auto shader :
             {ssr.pyramidCopyCS, ssr.pyramidDownCS, ssr.copyPS, ssr.tracePS, ssr.compositePS})
        {
            if (shader.IsValid())
                gfx.DestroyShader(shader);
        }
        if (ssr.sampler.IsValid())
            gfx.DestroySampler(ssr.sampler);
    }
    ssr = {};
}

} // namespace SagaEngine::Render::Backend
