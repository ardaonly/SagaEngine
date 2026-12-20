// SPDX-License-Identifier: MPL-2.0
/// @file DiligentToneMapPass.cpp
/// @brief Tone mapping as a render graph pass on the graphics adapter: the
///        HDR scene texture in, the back buffer out, or SMAA's input when
///        edge smoothing follows.

#include "SagaEngine/Render/Backend/Diligent/DiligentRenderBackendPrivate.h"

#include "SagaEngine/Core/Profiling/ProfilerMacros.h"
#include "SagaEngine/Render/Backend/Diligent/DiligentNativeTextureFactory.h"

#include <algorithm>
#include <cmath>
#include <vector>

namespace SagaEngine::Render::Backend
{

namespace
{

// Binding slots of the tone map layout. The shader reads them by their
// graphics names: SagaTexture0 and SagaTexture3 with their samplers in the
// next slot, SagaTexture5 without one, and the inline constants
// SagaConstants2.
constexpr std::uint32_t kSceneTextureSlot = 0u;
constexpr std::uint32_t kPostConstantsSlot = 2u;
constexpr std::uint32_t kBloomTextureSlot = 3u;
constexpr std::uint32_t kExposureTextureSlot = 5u;

/// Auto exposure exposes the measured average as this luminance.
constexpr float kMiddleGrey = 0.18f;

/// Mirrors cbuffer SagaConstants2 of the tone map shader.
struct ToneMapConstants
{
    GpuFloat4 post{};  ///< x exposure, y tone mapper (1 ACES, 2 AgX), z premultiply, w auto
    GpuFloat4 bloom{}; ///< x intensity (0 off), y 1 / levels summed into the bloom
};

[[nodiscard]] Gfx::GraphicsBindingLayoutDesc MakeToneMapLayout()
{
    Gfx::GraphicsBindingLayoutDesc layout{};
    layout.debugName = "ToneMapLayout";

    AddFragmentTextureSlot(layout, kSceneTextureSlot);
    AddFragmentTextureSlot(layout, kBloomTextureSlot);

    // The measured brightness, one texel read with Load.
    Gfx::GraphicsBindingLayoutSlot exposure{};
    exposure.slot = kExposureTextureSlot;
    exposure.stableId = kExposureTextureSlot + 1u;
    exposure.type = Gfx::GraphicsBindingType::SampledTexture;
    exposure.stages = Gfx::kGraphicsShaderStageFragment;
    exposure.frequency = Gfx::GraphicsBindingFrequency::Pass;
    layout.slots.push_back(exposure);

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

[[nodiscard]] bool Same(const Gfx::GraphicsHandle& a, const Gfx::GraphicsHandle& b) noexcept
{
    return a.index == b.index && a.generation == b.generation;
}

/// Binding set that reads the current HDR scene texture, `bloom` and
/// `exposure`, or their fallbacks when bloom or auto exposure do not run.
[[nodiscard]] Gfx::BindingSetHandle BindingSetFor(DiligentBackendState& impl,
                                                  Gfx::TextureHandle bloom,
                                                  Gfx::TextureHandle exposure)
{
    auto& toneMap = impl.toneMap;
    const auto scene = impl.hdrTarget.color;
    if (!bloom.IsValid())
        bloom = toneMap.bloomFallback;
    if (!exposure.IsValid())
        exposure = toneMap.exposureFallback;
    if (toneMap.bindingSet.IsValid() && Same(toneMap.boundScene, scene) &&
        Same(toneMap.boundBloom, bloom) && Same(toneMap.boundExposure, exposure))
    {
        return toneMap.bindingSet;
    }
    ForgetToneMapInput(impl);

    Gfx::GraphicsBindingSetDesc desc{};
    desc.debugName = "ToneMapInputs";
    desc.layout = toneMap.layout;
    AddFragmentTextureRefs(desc, kSceneTextureSlot, scene, toneMap.sampler);
    AddFragmentTextureRefs(desc, kBloomTextureSlot, bloom, toneMap.sampler);
    Gfx::GraphicsBindingResourceRef exposureRef{};
    exposureRef.slot = kExposureTextureSlot;
    exposureRef.stableId = kExposureTextureSlot + 1u;
    exposureRef.kind = Gfx::GraphicsResourceKind::Texture;
    exposureRef.handle = exposure;
    desc.resources.push_back(exposureRef);

    toneMap.bindingSet = impl.graphics->CreateBindingSet(desc);
    if (toneMap.bindingSet.IsValid())
    {
        toneMap.boundScene = scene;
        toneMap.boundBloom = bloom;
        toneMap.boundExposure = exposure;
    }
    return toneMap.bindingSet;
}

} // namespace

void AddFragmentTextureSlot(Gfx::GraphicsBindingLayoutDesc& layout, std::uint32_t slot)
{
    Gfx::GraphicsBindingLayoutSlot texture{};
    texture.slot = slot;
    texture.stableId = slot + 1u;
    texture.type = Gfx::GraphicsBindingType::SampledTexture;
    texture.stages = Gfx::kGraphicsShaderStageFragment;
    texture.frequency = Gfx::GraphicsBindingFrequency::Pass;
    texture.pairedSamplerSlot = slot + 1u;
    layout.slots.push_back(texture);

    Gfx::GraphicsBindingLayoutSlot sampler{};
    sampler.slot = slot + 1u;
    sampler.stableId = slot + 2u;
    sampler.type = Gfx::GraphicsBindingType::Sampler;
    sampler.stages = Gfx::kGraphicsShaderStageFragment;
    sampler.frequency = Gfx::GraphicsBindingFrequency::Pass;
    layout.slots.push_back(sampler);
}

void AddFragmentTextureRefs(Gfx::GraphicsBindingSetDesc& desc,
                            std::uint32_t slot,
                            Gfx::TextureHandle texture,
                            Gfx::SamplerHandle sampler)
{
    Gfx::GraphicsBindingResourceRef textureRef{};
    textureRef.slot = slot;
    textureRef.stableId = slot + 1u;
    textureRef.kind = Gfx::GraphicsResourceKind::Texture;
    textureRef.handle = texture;
    desc.resources.push_back(textureRef);

    Gfx::GraphicsBindingResourceRef samplerRef{};
    samplerRef.slot = slot + 1u;
    samplerRef.stableId = slot + 2u;
    samplerRef.kind = Gfx::GraphicsResourceKind::Sampler;
    samplerRef.handle = sampler;
    desc.resources.push_back(samplerRef);
}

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

    Gfx::TextureDesc black{};
    black.debugName = "BloomFallback";
    const std::uint8_t blackTexel[4] = {0u, 0u, 0u, 0u};
    Gfx::GraphicsDataView blackData{};
    blackData.data = blackTexel;
    blackData.sizeBytes = sizeof(blackTexel);
    toneMap.bloomFallback = gfx.CreateTexture(black, blackData);

    Gfx::TextureDesc noExposure{};
    noExposure.debugName = "ExposureFallback";
    noExposure.format = Gfx::ResourceFormat::R32Float;
    const float zero = 0.0f;
    Gfx::GraphicsDataView zeroData{};
    zeroData.data = &zero;
    zeroData.sizeBytes = sizeof(zero);
    toneMap.exposureFallback = gfx.CreateTexture(noExposure, zeroData);

    if (!toneMap.vertexShader.IsValid() || !toneMap.pixelShader.IsValid() ||
        !toneMap.sampler.IsValid() || !toneMap.layout.IsValid() ||
        !toneMap.bloomFallback.IsValid() || !toneMap.exposureFallback.IsValid())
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
    toneMap.boundBloom = {};
    toneMap.boundExposure = {};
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
        for (const auto texture : {toneMap.bloomFallback, toneMap.exposureFallback})
        {
            if (texture.IsValid())
                gfx.DestroyTexture(texture);
        }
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
/// so SMAA blends coverage edges cleanly; without it, the back buffer. A
/// valid `bloom` is mixed in before exposure, and a valid `exposure` sets it
/// from the brightness auto exposure measured.
[[nodiscard]] bool AddToneMapPass(DiligentBackendState& impl,
                                  const Scene::PostProcessData& post,
                                  const SmaaFrame* smaa,
                                  const BloomFrame& bloom,
                                  Gfx::TextureHandle exposure)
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
    const auto bindingSet = BindingSetFor(impl, bloom.texture, exposure);
    if (!pipeline.IsValid() || !bindingSet.IsValid())
        return false;

    ToneMapConstants constants{};
    const bool autoExposure = exposure.IsValid();
    constants.post = {autoExposure ? kMiddleGrey * std::exp2(post.exposureCompensation)
                                   : std::max(post.exposure, 0.0f),
                      static_cast<float>(post.toneMapper),
                      smaa ? 1.0f : 0.0f,
                      autoExposure ? 1.0f : 0.0f};
    if (bloom.texture.IsValid())
        constants.bloom = {std::min(post.bloomIntensity, 1.0f),
                           1.0f / static_cast<float>(bloom.levels),
                           0.0f,
                           0.0f};
    const auto extent = impl.graphics->GetSwapchainExtent();

    auto& graph = impl.frameGraph;
    const auto scene = graph.ImportTexture("HdrSceneColor", impl.hdrTarget.color);
    std::vector<RG::RGResourceUsage> inputs{{scene, RG::RGAccess::Read}};
    if (bloom.texture.IsValid())
        inputs.push_back({graph.ImportTexture("Bloom", bloom.texture), RG::RGAccess::Read});
    if (autoExposure)
        inputs.push_back({graph.ImportTexture("Exposure", exposure), RG::RGAccess::Read});
    const auto output = smaa ? graph.ImportTexture("SmaaColor", smaa->color)
                             : graph.ImportSwapchain();
    const bool toBackBuffer = smaa == nullptr;
    graph.AddPass("ToneMap",
                  inputs,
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

bool AddPostProcessPasses(DiligentBackendState& impl,
                          const Scene::PostProcessData& post,
                          float frameSeconds)
{
    if (!impl.graphics || !impl.runtime || !impl.runtime->SwapChain())
        return false;

    // Depth of field, motion blur, bloom and auto exposure read the scene
    // before it is tone mapped, and depth of field and motion blur blur it
    // first.
    AddDepthOfFieldPasses(impl);
    AddMotionBlurPasses(impl);
    const auto bloom = AddBloomPass(impl, post);
    const auto exposure = AddAutoExposurePass(impl, post, frameSeconds);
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
            AddToneMapPass(impl, post, &frame, bloom, exposure))
        {
            AddSmaaPasses(impl, frame);
            return true;
        }
        // Nothing was added yet, so the frame is tone mapped as without SMAA.
    }
    return AddToneMapPass(impl, post, nullptr, bloom, exposure);
}

} // namespace SagaEngine::Render::Backend
