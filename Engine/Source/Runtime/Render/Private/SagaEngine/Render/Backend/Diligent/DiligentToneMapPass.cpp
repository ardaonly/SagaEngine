// SPDX-License-Identifier: MPL-2.0
/// @file DiligentToneMapPass.cpp
/// @brief Tone mapping as a render graph pass on the graphics adapter: the
///        HDR scene texture in, the back buffer out, or SMAA's input when
///        edge smoothing follows.

#include "SagaEngine/Render/Backend/Diligent/DiligentRenderBackendPrivate.h"

#include "SagaEngine/Core/Profiling/ProfilerMacros.h"
#include "SagaEngine/Render/Backend/Diligent/DiligentNativeTextureFactory.h"

#include <algorithm>

namespace SagaEngine::Render::Backend
{

namespace
{

// Binding slots of the tone map layout. The shader reads them by their
// graphics names: SagaTexture0, its sampler SagaTexture0_sampler, and the
// inline constants SagaConstants2.
constexpr std::uint32_t kSceneTextureSlot = 0u;
constexpr std::uint32_t kSceneSamplerSlot = 1u;
constexpr std::uint32_t kPostConstantsSlot = 2u;

/// Mirrors cbuffer SagaConstants2 of the tone map shader.
struct ToneMapConstants
{
    GpuFloat4 post{}; ///< x exposure, y tone mapper (1 ACES, 2 AgX), z premultiply
};

[[nodiscard]] Gfx::GraphicsBindingLayoutDesc MakeToneMapLayout()
{
    Gfx::GraphicsBindingLayoutDesc layout{};
    layout.debugName = "ToneMapLayout";

    Gfx::GraphicsBindingLayoutSlot texture{};
    texture.slot = kSceneTextureSlot;
    texture.stableId = 1u;
    texture.type = Gfx::GraphicsBindingType::SampledTexture;
    texture.stages = Gfx::kGraphicsShaderStageFragment;
    texture.frequency = Gfx::GraphicsBindingFrequency::Pass;
    texture.pairedSamplerSlot = kSceneSamplerSlot;
    layout.slots.push_back(texture);

    Gfx::GraphicsBindingLayoutSlot sampler{};
    sampler.slot = kSceneSamplerSlot;
    sampler.stableId = 2u;
    sampler.type = Gfx::GraphicsBindingType::Sampler;
    sampler.stages = Gfx::kGraphicsShaderStageFragment;
    sampler.frequency = Gfx::GraphicsBindingFrequency::Pass;
    layout.slots.push_back(sampler);

    Gfx::GraphicsBindingLayoutSlot constants{};
    constants.slot = kPostConstantsSlot;
    constants.stableId = 3u;
    constants.type = Gfx::GraphicsBindingType::InlineConstants;
    constants.stages = Gfx::kGraphicsShaderStageFragment;
    constants.frequency = Gfx::GraphicsBindingFrequency::Pass;
    constants.constantBytes = sizeof(ToneMapConstants);
    layout.slots.push_back(constants);
    return layout;
}

/// Pipeline for the formats it writes, created on first use. A composite
/// pipeline blends over the back buffer; the other one overwrites SMAA's
/// input and draws without depth.
[[nodiscard]] Gfx::PipelineHandle FindOrCreatePipeline(DiligentBackendState& impl,
                                                       Gfx::ResourceFormat colorFormat,
                                                       Gfx::ResourceFormat depthFormat,
                                                       bool composite)
{
    auto& toneMap = impl.toneMap;
    for (const auto& entry : toneMap.pipelines)
    {
        if (entry.colorFormat == colorFormat && entry.depthFormat == depthFormat &&
            entry.composite == composite)
            return entry.handle;
    }

    Gfx::PipelineDesc desc{};
    desc.debugName = "ToneMapPipeline";
    desc.vertexShader = toneMap.vertexShader;
    desc.fragmentShader = toneMap.pixelShader;
    desc.colorFormat = colorFormat;
    desc.depthFormat = depthFormat;
    desc.depthTest = false;
    desc.depthWrite = false;
    desc.cullMode = Gfx::CullMode::None;
    // The scene target is cleared to transparent black, so its alpha is the
    // coverage of what was drawn. Compositing over the back buffer keeps
    // whatever an earlier view left there; with SMAA its last pass does that.
    desc.alphaBlend = composite;
    desc.bindingLayout = toneMap.layout;
    const auto pipeline = impl.graphics->CreatePipeline(desc);
    // A failed format pair is remembered too, so it is not retried each frame.
    toneMap.pipelines.push_back({colorFormat, depthFormat, composite, pipeline});
    if (!pipeline.IsValid())
        LOG_CAT_ERROR(Render, "Tone map: pipeline creation failed");
    return pipeline;
}

/// Binding set that reads the current HDR scene texture.
[[nodiscard]] Gfx::BindingSetHandle BindingSetForScene(DiligentBackendState& impl)
{
    auto& toneMap = impl.toneMap;
    const auto scene = impl.hdrTarget.color;
    if (toneMap.bindingSet.IsValid() && toneMap.boundScene.index == scene.index &&
        toneMap.boundScene.generation == scene.generation)
    {
        return toneMap.bindingSet;
    }
    ForgetToneMapInput(impl);

    Gfx::GraphicsBindingSetDesc desc{};
    desc.debugName = "ToneMapInputs";
    desc.layout = toneMap.layout;
    Gfx::GraphicsBindingResourceRef texture{};
    texture.slot = kSceneTextureSlot;
    texture.stableId = 1u;
    texture.kind = Gfx::GraphicsResourceKind::Texture;
    texture.handle = scene;
    desc.resources.push_back(texture);
    Gfx::GraphicsBindingResourceRef sampler{};
    sampler.slot = kSceneSamplerSlot;
    sampler.stableId = 2u;
    sampler.kind = Gfx::GraphicsResourceKind::Sampler;
    sampler.handle = toneMap.sampler;
    desc.resources.push_back(sampler);

    toneMap.bindingSet = impl.graphics->CreateBindingSet(desc);
    if (toneMap.bindingSet.IsValid())
        toneMap.boundScene = scene;
    return toneMap.bindingSet;
}

} // namespace

bool CreateToneMapResources(DiligentBackendState& impl)
{
    auto& gfx = *impl.graphics;
    auto& toneMap = impl.toneMap;

    Gfx::ShaderDesc vs{};
    vs.debugName = "Fullscreen VS";
    vs.sourceIdentity = "SagaEngine/Render/Fullscreen.vs";
    vs.stage = Gfx::ShaderStage::Vertex;
    vs.source = FullscreenVertexShaderSource();
    toneMap.vertexShader = gfx.CreateShader(vs);

    Gfx::ShaderDesc ps{};
    ps.debugName = "Tone Map PS";
    ps.sourceIdentity = "SagaEngine/Render/ToneMap.ps";
    ps.stage = Gfx::ShaderStage::Fragment;
    ps.source = ToneMapPixelShaderSource();
    toneMap.pixelShader = gfx.CreateShader(ps);

    // The scene target has one mip; the render scale makes it smaller than
    // the back buffer, and bilinear filtering upsamples it.
    Gfx::SamplerDesc sampler{};
    sampler.debugName = "ToneMapSceneSampler";
    toneMap.sampler = gfx.CreateSampler(sampler);

    toneMap.layout = gfx.CreateBindingLayout(MakeToneMapLayout());

    if (!toneMap.vertexShader.IsValid() || !toneMap.pixelShader.IsValid() ||
        !toneMap.sampler.IsValid() || !toneMap.layout.IsValid())
    {
        LOG_CAT_ERROR(Render, "Tone map: failed to create shaders, sampler or layout");
        DestroyToneMapResources(impl);
        return false;
    }
    return true;
}

void ForgetToneMapInput(DiligentBackendState& impl) noexcept
{
    auto& toneMap = impl.toneMap;
    if (impl.graphics && toneMap.bindingSet.IsValid())
        impl.graphics->DestroyBindingSet(toneMap.bindingSet);
    toneMap.bindingSet = {};
    toneMap.boundScene = {};
}

void DestroyToneMapResources(DiligentBackendState& impl) noexcept
{
    ForgetToneMapInput(impl);
    auto& toneMap = impl.toneMap;
    if (impl.graphics)
    {
        auto& gfx = *impl.graphics;
        for (const auto& entry : toneMap.pipelines)
        {
            if (entry.handle.IsValid())
                gfx.DestroyPipeline(entry.handle);
        }
        if (toneMap.layout.IsValid())
            gfx.DestroyBindingLayout(toneMap.layout);
        if (toneMap.sampler.IsValid())
            gfx.DestroySampler(toneMap.sampler);
        if (toneMap.pixelShader.IsValid())
            gfx.DestroyShader(toneMap.pixelShader);
        if (toneMap.vertexShader.IsValid())
            gfx.DestroyShader(toneMap.vertexShader);
    }
    toneMap = {};
}

namespace
{

/// Adds the tone map pass. With `smaa` it writes SMAA's input, premultiplied
/// so SMAA blends coverage edges cleanly; without it, the back buffer.
[[nodiscard]] bool AddToneMapPass(DiligentBackendState& impl,
                                  const Scene::PostProcessData& post,
                                  const SmaaFrame* smaa)
{
    if (!impl.graphics || !impl.toneMap.layout.IsValid() || !impl.hdrTarget.color.IsValid())
        return false;

    const auto& scDesc = impl.runtime->SwapChain()->GetDesc();
    const auto pipeline =
        smaa ? FindOrCreatePipeline(impl, smaa->colorFormat, Gfx::ResourceFormat::Unknown, false)
             : FindOrCreatePipeline(impl,
                                    FromNativeTextureFormat(scDesc.ColorBufferFormat),
                                    FromNativeTextureFormat(scDesc.DepthBufferFormat),
                                    true);
    const auto bindingSet = BindingSetForScene(impl);
    if (!pipeline.IsValid() || !bindingSet.IsValid())
        return false;

    ToneMapConstants constants{};
    constants.post = {std::max(post.exposure, 0.0f),
                      static_cast<float>(post.toneMapper),
                      smaa ? 1.0f : 0.0f,
                      0.0f};
    const auto extent = impl.graphics->GetSwapchainExtent();

    auto& graph = impl.frameGraph;
    const auto scene = graph.ImportTexture("HdrSceneColor", impl.hdrTarget.color);
    const auto output = smaa ? graph.ImportTexture("SmaaColor", smaa->color)
                             : graph.ImportSwapchain();
    const bool toBackBuffer = smaa == nullptr;
    graph.AddPass("ToneMap",
                  {{scene, RG::RGAccess::Read}},
                  {{output, RG::RGAccess::Write}},
                  [=](RG::RGPassContext& context) {
                      SAGA_PROFILE_BLOCK("Render::ToneMapPass");
                      const auto target = context.Texture(output);
                      Gfx::GraphicsRenderPassDesc pass{};
                      pass.colorCount = 1u;
                      pass.colors[0].target = target;
                      pass.colors[0].load = Gfx::GraphicsLoadOp::Load;
                      // The back buffer pipeline names the back buffer's depth
                      // format, so the pass binds its depth too. Nothing reads
                      // or writes it. SMAA's input has no depth.
                      if (toBackBuffer)
                      {
                          pass.depth.target = target;
                          pass.depth.load = Gfx::GraphicsLoadOp::Load;
                      }

                      Gfx::GraphicsViewport viewport{};
                      viewport.width = static_cast<float>(extent.width);
                      viewport.height = static_cast<float>(extent.height);

                      auto& commands = context.Commands();
                      (void)(commands.BeginRenderPass(pass) && commands.SetViewport(viewport) &&
                             commands.SetPipeline(pipeline) && commands.SetBindingSet(bindingSet) &&
                             commands.SetConstants(kPostConstantsSlot, constants) &&
                             commands.Draw({3u, 1u, 0u, 0u}) && commands.EndRenderPass());
                  });
    return true;
}

} // namespace

bool AddPostProcessPasses(DiligentBackendState& impl, const Scene::PostProcessData& post)
{
    if (!impl.graphics || !impl.runtime || !impl.runtime->SwapChain())
        return false;

    const auto& aa = impl.quality.applied.antiAliasing;
    if (aa.mode == Quality::AntiAliasingMode::Smaa)
    {
        const auto& scDesc = impl.runtime->SwapChain()->GetDesc();
        SmaaFrame frame{};
        if (PrepareSmaa(impl,
                        aa.smaa,
                        FromNativeTextureFormat(scDesc.ColorBufferFormat),
                        impl.graphics->GetSwapchainExtent(),
                        frame) &&
            AddToneMapPass(impl, post, &frame))
        {
            AddSmaaPasses(impl, frame);
            return true;
        }
        // Nothing was added yet, so the frame is tone mapped as without SMAA.
    }
    return AddToneMapPass(impl, post, nullptr);
}

} // namespace SagaEngine::Render::Backend
