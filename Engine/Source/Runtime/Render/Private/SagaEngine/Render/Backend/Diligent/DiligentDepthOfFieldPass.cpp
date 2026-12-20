// SPDX-License-Identifier: MPL-2.0
/// @file DiligentDepthOfFieldPass.cpp
/// @brief Depth of field on the HDR scene, before bloom and tone mapping:
///        each pixel's circle of confusion comes from its depth and a thin
///        lens, the blur is gathered on a golden-angle disc at full or half
///        size, and a draw blends it over the scene where it is wider than
///        about a pixel, so what is in focus keeps its full detail.

#include "SagaEngine/Core/Profiling/ProfilerMacros.h"
#include "SagaEngine/Render/Backend/Diligent/DiligentRenderBackendPrivate.h"

#include <algorithm>
#include <cmath>
#include <string>
#include <utility>

#include "DiligentDepthOfFieldShaders.inl"

namespace SagaEngine::Render::Backend
{

namespace
{

constexpr std::uint32_t kConstantsSlot = 0u;
// The prepare pass: the scene's colour and depth, and what it writes.
constexpr std::uint32_t kSceneColorSlot = 1u;
constexpr std::uint32_t kSceneDepthSlot = 2u;
constexpr std::uint32_t kInputWrittenSlot = 3u;
// The gather: the colour and radius, and the blur.
constexpr std::uint32_t kInputSlot = 1u;
constexpr std::uint32_t kBlurWrittenSlot = 2u;
// The composite: the blur with its sampler.
constexpr std::uint32_t kBlurSlot = 1u;
constexpr std::uint32_t kBlurSamplerSlot = 2u;

/// The sensor the focal length is worked out on, in metres across.
constexpr float kSensorWidth = 0.036f;

[[nodiscard]] Gfx::GraphicsBindingLayoutSlot LayoutSlot(std::uint32_t slot,
                                                        Gfx::GraphicsBindingType type,
                                                        bool compute,
                                                        std::uint32_t constantBytes = 0u)
{
    Gfx::GraphicsBindingLayoutSlot entry{};
    entry.stableId = (entry.slot = slot) + 1u;
    entry.type = type;
    entry.constantBytes = constantBytes;
    entry.stages = compute ? Gfx::kGraphicsShaderStageCompute : Gfx::kGraphicsShaderStageFragment;
    entry.frequency = Gfx::GraphicsBindingFrequency::Pass;
    return entry;
}

[[nodiscard]] Gfx::ShaderHandle Compile(Gfx::IGraphicsBackend& gfx,
                                        const char* name,
                                        Gfx::ShaderStage stage,
                                        const char* source)
{
    Gfx::ShaderDesc desc{};
    desc.debugName = name;
    desc.sourceIdentity = std::string("SagaEngine/Render/") + name;
    desc.stage = stage;
    desc.source = source;
    return gfx.CreateShader(desc);
}

[[nodiscard]] bool EnsureShared(DiligentBackendState& impl)
{
    auto& dof = impl.depthOfField;
    if (dof.sharedReady)
        return true;
    if (dof.sharedFailed || !impl.toneMap.vertexShader.IsValid())
        return false;
    using Type = Gfx::GraphicsBindingType;
    namespace Shaders = DepthOfFieldShaders;
    auto& gfx = *impl.graphics;
    dof.prepareCS = Compile(
        gfx, "DepthOfFieldPrepare.cs", Gfx::ShaderStage::Compute, Shaders::kPrepareCS);
    dof.gatherCS = Compile(
        gfx, "DepthOfFieldGather.cs", Gfx::ShaderStage::Compute, Shaders::kGatherCS);
    dof.compositePS = Compile(
        gfx, "DepthOfFieldComposite.ps", Gfx::ShaderStage::Fragment, Shaders::kCompositePS);

    Gfx::GraphicsBindingLayoutDesc prepare{};
    prepare.debugName = "DepthOfFieldPrepareLayout";
    prepare.slots = {
        LayoutSlot(kConstantsSlot, Type::InlineConstants, true, sizeof(DepthOfFieldConstants)),
        LayoutSlot(kSceneColorSlot, Type::SampledTexture, true),
        LayoutSlot(kSceneDepthSlot, Type::SampledTexture, true),
        LayoutSlot(kInputWrittenSlot, Type::StorageTexture, true)};
    dof.prepareLayout = gfx.CreateBindingLayout(prepare);
    Gfx::GraphicsBindingLayoutDesc gather{};
    gather.debugName = "DepthOfFieldGatherLayout";
    gather.slots = {
        LayoutSlot(kConstantsSlot, Type::InlineConstants, true, sizeof(DepthOfFieldConstants)),
        LayoutSlot(kInputSlot, Type::SampledTexture, true),
        LayoutSlot(kBlurWrittenSlot, Type::StorageTexture, true)};
    dof.gatherLayout = gfx.CreateBindingLayout(gather);
    Gfx::GraphicsBindingLayoutDesc composite{};
    composite.debugName = "DepthOfFieldCompositeLayout";
    auto blur = LayoutSlot(kBlurSlot, Type::SampledTexture, false);
    blur.pairedSamplerSlot = kBlurSamplerSlot;
    composite.slots = {blur, LayoutSlot(kBlurSamplerSlot, Type::Sampler, false)};
    dof.compositeLayout = gfx.CreateBindingLayout(composite);

    Gfx::SamplerDesc sampler{};
    sampler.debugName = "DepthOfFieldSampler";
    dof.sampler = gfx.CreateSampler(sampler);

    if (dof.prepareCS.IsValid() && dof.prepareLayout.IsValid())
        dof.prepare = gfx.CreatePipeline(
            Gfx::MakeComputePipelineDesc("DepthOfFieldPrepare", dof.prepareCS, dof.prepareLayout));
    if (dof.gatherCS.IsValid() && dof.gatherLayout.IsValid())
        dof.gather = gfx.CreatePipeline(
            Gfx::MakeComputePipelineDesc("DepthOfFieldGather", dof.gatherCS, dof.gatherLayout));
    if (dof.compositePS.IsValid() && dof.compositeLayout.IsValid())
    {
        Gfx::PipelineDesc desc{};
        desc.debugName = "DepthOfFieldComposite";
        desc.vertexShader = impl.toneMap.vertexShader;
        desc.fragmentShader = dof.compositePS;
        desc.colorFormat = Gfx::ResourceFormat::Rgba16Float;
        desc.depthFormat = Gfx::ResourceFormat::Unknown;
        desc.depthTest = false;
        desc.depthWrite = false;
        desc.cullMode = Gfx::CullMode::None;
        desc.alphaBlend = true;
        desc.bindingLayout = dof.compositeLayout;
        dof.composite = gfx.CreatePipeline(desc);
    }
    dof.sharedReady = dof.prepare.IsValid() && dof.gather.IsValid() && dof.composite.IsValid() &&
                      dof.sampler.IsValid();
    if (!dof.sharedReady)
    {
        LOG_CAT_ERROR(Render, "Depth of field: failed to create the shaders or pipelines");
        dof.sharedFailed = true;
    }
    return dof.sharedReady;
}

void ReleaseTargets(DiligentBackendState& impl) noexcept
{
    auto& dof = impl.depthOfField;
    if (impl.graphics)
    {
        for (const auto set : {dof.prepareInputs, dof.gatherInputs, dof.compositeInputs})
        {
            if (set.IsValid())
                impl.graphics->DestroyBindingSet(set);
        }
        for (const auto texture : {dof.input, dof.blurred})
        {
            if (texture.IsValid())
                impl.graphics->DestroyTexture(texture);
        }
    }
    dof.prepareInputs = {};
    dof.gatherInputs = {};
    dof.compositeInputs = {};
    dof.input = {};
    dof.blurred = {};
    dof.width = 0;
    dof.height = 0;
    dof.sceneColor = {};
    dof.sceneDepth = {};
}

[[nodiscard]] bool Same(const Gfx::GraphicsHandle& a, const Gfx::GraphicsHandle& b) noexcept
{
    return a.index == b.index && a.generation == b.generation;
}

/// A binding set of `layout` that reads or writes each of `textures` at
/// the slot paired with it, and the blur sampler at `samplerSlot` when it
/// is not zero.
[[nodiscard]] Gfx::BindingSetHandle MakeSet(
    DiligentBackendState& impl,
    const char* name,
    Gfx::BindingLayoutHandle layout,
    std::initializer_list<std::pair<std::uint32_t, Gfx::TextureHandle>> textures,
    std::uint32_t samplerSlot = 0u)
{
    Gfx::GraphicsBindingSetDesc desc{};
    desc.debugName = name;
    desc.layout = layout;
    for (const auto& [slot, texture] : textures)
    {
        auto& ref = desc.resources.emplace_back();
        ref.stableId = (ref.slot = slot) + 1u;
        ref.kind = Gfx::GraphicsResourceKind::Texture;
        ref.handle = texture;
    }
    if (samplerSlot != 0u)
    {
        auto& ref = desc.resources.emplace_back();
        ref.stableId = (ref.slot = samplerSlot) + 1u;
        ref.kind = Gfx::GraphicsResourceKind::Sampler;
        ref.handle = impl.depthOfField.sampler;
    }
    return impl.graphics->CreateBindingSet(desc);
}

/// The two targets at the blur size and the sets that read the scene,
/// made again when the scene's targets or the size change.
[[nodiscard]] bool EnsureTargets(DiligentBackendState& impl,
                                 std::uint32_t width,
                                 std::uint32_t height)
{
    auto& dof = impl.depthOfField;
    const auto& scene = impl.hdrTarget;
    if (dof.input.IsValid() && dof.width == width && dof.height == height &&
        Same(dof.sceneColor, scene.color) && Same(dof.sceneDepth, scene.depth))
        return true;
    ReleaseTargets(impl);
    auto& gfx = *impl.graphics;
    Gfx::TextureDesc desc{};
    desc.width = width;
    desc.height = height;
    desc.format = Gfx::ResourceFormat::Rgba16Float;
    desc.usage = Gfx::TextureUsageFlags::Storage | Gfx::TextureUsageFlags::Sampled;
    desc.debugName = "DepthOfFieldInput";
    dof.input = gfx.CreateTexture(desc);
    desc.debugName = "DepthOfFieldBlur";
    dof.blurred = gfx.CreateTexture(desc);
    if (dof.input.IsValid() && dof.blurred.IsValid())
    {
        dof.prepareInputs = MakeSet(impl,
                                    "DepthOfFieldPrepareInputs",
                                    dof.prepareLayout,
                                    {{kSceneColorSlot, scene.color},
                                     {kSceneDepthSlot, scene.depth},
                                     {kInputWrittenSlot, dof.input}});
        dof.gatherInputs = MakeSet(impl,
                                   "DepthOfFieldGatherInputs",
                                   dof.gatherLayout,
                                   {{kInputSlot, dof.input}, {kBlurWrittenSlot, dof.blurred}});
        dof.compositeInputs = MakeSet(impl,
                                      "DepthOfFieldCompositeInputs",
                                      dof.compositeLayout,
                                      {{kBlurSlot, dof.blurred}},
                                      kBlurSamplerSlot);
    }
    if (!dof.prepareInputs.IsValid() || !dof.gatherInputs.IsValid() ||
        !dof.compositeInputs.IsValid())
    {
        LOG_CAT_ERROR(Render, "Depth of field: failed to create its targets or their sets");
        ReleaseTargets(impl);
        return false;
    }
    dof.width = width;
    dof.height = height;
    dof.sceneColor = scene.color;
    dof.sceneDepth = scene.depth;
    return true;
}

void Store(GpuFloat4x4& dst, const ::SagaEngine::Math::Mat4& src) noexcept
{
    std::copy(src.Data(), src.Data() + 16, dst.m);
}

} // namespace

void PrepareDepthOfField(DiligentBackendState& impl,
                         const Quality::DepthOfFieldQuality& quality,
                         const Scene::DepthOfFieldData& lens,
                         const Scene::Camera& camera)
{
    auto& dof = impl.depthOfField;
    dof.active = false;
    const auto& scene = impl.hdrTarget;
    if (!quality.enabled || !lens.enabled || !impl.graphics || !scene.color.IsValid() ||
        !scene.depth.IsValid() || !(lens.fStop > 0.0f) || !(lens.focusDistance > 0.0f))
        return;
    // A perspective projection puts -1 in row 3 of column 2; its first
    // element is the cotangent of half the horizontal field of view.
    const float* m = camera.projection.Data();
    if (std::abs(m[11] + 1.0f) > 1e-4f || !(m[0] > 0.0f))
        return;
    ::SagaEngine::Math::Mat4 invProj;
    if (!camera.projection.InverseChecked(invProj) || !EnsureShared(impl))
        return;
    const std::uint32_t scale = quality.halfResolution ? 2u : 1u;
    if (!EnsureTargets(
            impl, (scene.width + scale - 1u) / scale, (scene.height + scale - 1u) / scale))
        return;

    // A thin lens of focal length f at f-number N focused at S blurs a point
    // at distance d into a disc of f^2 / (N (S - f)) * |d - S| / d on the
    // sensor; across the scene's width that is that share of its pixels.
    const float focal = lens.focalLengthMm > 0.0f ? lens.focalLengthMm * 0.001f
                                                  : 0.5f * kSensorWidth * m[0];
    const float focus = std::max(lens.focusDistance, focal * 1.01f);
    const float sensorDisc = focal * focal / (lens.fStop * (focus - focal));
    const float pixels = static_cast<float>(scene.width);
    const float radiusScale = 0.5f * sensorDisc / kSensorWidth * pixels;
    const float widest = std::max(quality.maxBlur * pixels, 1.0f);

    auto& c = dof.constants;
    Store(c.invProj, invProj);
    c.lens = {radiusScale, focus, widest, static_cast<float>(scale)};
    c.size = {static_cast<float>(dof.width),
              static_cast<float>(dof.height),
              static_cast<float>(scene.width),
              static_cast<float>(scene.height)};
    c.gather = {static_cast<float>(quality.samples), 0.0f, 0.0f, 0.0f};
    dof.active = true;
}

void AddDepthOfFieldPasses(DiligentBackendState& impl)
{
    auto& dof = impl.depthOfField;
    if (!dof.active)
        return;
    auto& graph = impl.frameGraph;
    const auto color = graph.ImportTexture("HdrSceneColor", impl.hdrTarget.color);
    const auto depth = graph.ImportTexture("HdrSceneDepth", impl.hdrTarget.depth);
    const auto input = graph.ImportTexture("DepthOfFieldInput", dof.input);
    const auto blurred = graph.ImportTexture("DepthOfFieldBlur", dof.blurred);
    graph.AddPass(
        "DepthOfField",
        {{color, RG::RGAccess::ReadWrite}, {depth, RG::RGAccess::Read}},
        {{input, RG::RGAccess::Write}, {blurred, RG::RGAccess::Write}},
        [&dof, &diagnostics = impl.currentFrameDiagnostics, color](RG::RGPassContext& context) {
            SAGA_PROFILE_BLOCK("Render::DepthOfField");
            auto& commands = context.Commands();
            if (!commands.BeginComputePass())
                return;
            const auto groupsX = (dof.width + 7u) / 8u;
            const auto groupsY = (dof.height + 7u) / 8u;
            bool ok = commands.SetPipeline(dof.prepare) &&
                      commands.SetBindingSet(dof.prepareInputs) &&
                      commands.SetConstants(kConstantsSlot, dof.constants) &&
                      commands.Dispatch(groupsX, groupsY, 1u);
            ok = ok && commands.SetPipeline(dof.gather) &&
                 commands.SetBindingSet(dof.gatherInputs) &&
                 commands.SetConstants(kConstantsSlot, dof.constants) &&
                 commands.Dispatch(groupsX, groupsY, 1u);
            ok = commands.EndComputePass() && ok;
            if (!ok)
                return;
            Gfx::GraphicsRenderPassDesc pass{};
            pass.colorCount = 1u;
            pass.colors[0].target = context.Texture(color);
            pass.colors[0].load = Gfx::GraphicsLoadOp::Load;
            Gfx::GraphicsViewport viewport{};
            viewport.width = dof.constants.size.z;
            viewport.height = dof.constants.size.w;
            ok = commands.BeginRenderPass(pass) && commands.SetViewport(viewport) &&
                 commands.SetPipeline(dof.composite) &&
                 commands.SetBindingSet(dof.compositeInputs) && commands.Draw({3u, 1u, 0u, 0u});
            ok = commands.EndRenderPass() && ok;
            if (ok)
            {
                ++diagnostics.depthOfFieldPassExecuted;
                diagnostics.depthOfFieldWidth = dof.width;
                diagnostics.depthOfFieldHeight = dof.height;
            }
        });
}

void DestroyDepthOfFieldResources(DiligentBackendState& impl, bool everything) noexcept
{
    ReleaseTargets(impl);
    auto& dof = impl.depthOfField;
    dof.active = false;
    if (!everything)
        return;
    if (impl.graphics)
    {
        auto& gfx = *impl.graphics;
        for (const auto pipeline : {dof.prepare, dof.gather, dof.composite})
        {
            if (pipeline.IsValid())
                gfx.DestroyPipeline(pipeline);
        }
        for (const auto layout : {dof.prepareLayout, dof.gatherLayout, dof.compositeLayout})
        {
            if (layout.IsValid())
                gfx.DestroyBindingLayout(layout);
        }
        for (const auto shader : {dof.prepareCS, dof.gatherCS, dof.compositePS})
        {
            if (shader.IsValid())
                gfx.DestroyShader(shader);
        }
        if (dof.sampler.IsValid())
            gfx.DestroySampler(dof.sampler);
    }
    dof = {};
}

} // namespace SagaEngine::Render::Backend
