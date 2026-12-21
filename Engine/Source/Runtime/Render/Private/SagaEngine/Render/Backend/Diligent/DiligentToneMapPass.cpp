// SPDX-License-Identifier: MPL-2.0
/// @file DiligentToneMapPass.cpp
/// @brief Tone mapping as a render graph pass on the graphics adapter: the
///        HDR scene texture in, the back buffer out, or SMAA's input when
///        edge smoothing follows.

#include "SagaEngine/Core/Profiling/ProfilerMacros.h"
#include "SagaEngine/Render/Backend/Diligent/DiligentNativeTextureFactory.h"
#include "SagaEngine/Render/Backend/Diligent/DiligentRenderBackendPrivate.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <vector>

namespace SagaEngine::Render::Backend
{

namespace
{

// Binding slots of the tone map layout. The shader reads them by their
// graphics names: SagaTexture0, SagaTexture3 and SagaTexture6 with their
// samplers in the next slot, SagaTexture5 without one, and the inline
// constants SagaConstants2.
constexpr std::uint32_t kSceneTextureSlot = 0u;
constexpr std::uint32_t kPostConstantsSlot = 2u;
constexpr std::uint32_t kBloomTextureSlot = 3u;
constexpr std::uint32_t kExposureTextureSlot = 5u;
constexpr std::uint32_t kLookTableSlot = 6u;

/// The white balance the grading leaves as it is.
constexpr float kNeutralTemperature = 6500.0f;

/// Auto exposure exposes the measured average as this luminance.
constexpr float kMiddleGrey = 0.18f;
/// How far from the centre, as a share of the way, chromatic aberration at
/// its strongest moves red and blue apart.
constexpr float kMostChromaticAberration = 0.01f;

/// Mirrors cbuffer SagaConstants2 of the tone map shader.
struct ToneMapConstants
{
    GpuFloat4 post{};  ///< x exposure, y tone mapper (1 ACES, 2 AgX), z premultiply, w auto
    GpuFloat4 bloom{}; ///< x intensity (0 off), y 1 / levels summed into the bloom
    GpuFloat4 grade{}; ///< x grading on, y saturation, z contrast, w look table intensity
    std::array<GpuFloat4, 3> balance{}; ///< rows of the white balance matrix
    GpuFloat4 slope{};
    GpuFloat4 offset{};
    GpuFloat4 power{};
    GpuFloat4 lens{};  ///< x vignette, y grain, z chromatic aberration, w width / height
    GpuFloat4 grain{}; ///< x this frame's grain seed
};

using Matrix3 = std::array<std::array<float, 3>, 3>;

[[nodiscard]] Matrix3 Multiply(const Matrix3& a, const Matrix3& b) noexcept
{
    Matrix3 out{};
    for (std::size_t r = 0; r < 3u; ++r)
        for (std::size_t c = 0; c < 3u; ++c)
            out[r][c] = a[r][0] * b[0][c] + a[r][1] * b[1][c] + a[r][2] * b[2][c];
    return out;
}

[[nodiscard]] std::array<float, 3> Apply(const Matrix3& m, const std::array<float, 3>& v) noexcept
{
    return {m[0][0] * v[0] + m[0][1] * v[1] + m[0][2] * v[2],
            m[1][0] * v[0] + m[1][1] * v[1] + m[1][2] * v[2],
            m[2][0] * v[0] + m[2][1] * v[1] + m[2][2] * v[2]};
}

/// The chromaticity (CIE xy) of white light at `temperature` kelvin: the
/// daylight locus from 4000 K up, the Planckian locus below it (Kang et al.
/// 2002), each a cubic in 1 / T.
[[nodiscard]] std::array<float, 2> WhiteAt(float temperature) noexcept
{
    const double t = std::clamp(static_cast<double>(temperature), 1500.0, 15000.0);
    const double t2 = t * t;
    const double t3 = t2 * t;
    double x = 0.0;
    double y = 0.0;
    if (t >= 4000.0)
    {
        x = t <= 7000.0 ? -4.6070e9 / t3 + 2.9678e6 / t2 + 0.09911e3 / t + 0.244063
                        : -2.0064e9 / t3 + 1.9018e6 / t2 + 0.24748e3 / t + 0.237040;
        y = -3.0 * x * x + 2.87 * x - 0.275;
    }
    else
    {
        x = -0.2661239e9 / t3 - 0.2343589e6 / t2 + 0.8776956e3 / t + 0.179910;
        y = t <= 2222.0 ? -1.1063814 * x * x * x - 1.34811020 * x * x + 2.18555832 * x - 0.20219683
                        : -0.9549476 * x * x * x - 1.37418593 * x * x + 2.09137015 * x - 0.16748867;
    }
    return {static_cast<float>(x), static_cast<float>(y)};
}

/// The white of `temperature` moved by `tint` across the locus in CIE 1960
/// uv, as a colour in XYZ with Y = 1. A positive tint moves it towards
/// green, so balancing for it turns the image magenta.
[[nodiscard]] std::array<float, 3> WhiteXyz(float temperature, float tint) noexcept
{
    const auto toUv = [](std::array<float, 2> xy) {
        const float d = -2.0f * xy[0] + 12.0f * xy[1] + 3.0f;
        return std::array<float, 2>{4.0f * xy[0] / d, 6.0f * xy[1] / d};
    };
    auto uv = toUv(WhiteAt(temperature));
    const auto next = toUv(WhiteAt(temperature + 10.0f));
    float du = next[0] - uv[0];
    float dv = next[1] - uv[1];
    const float length = std::sqrt(du * du + dv * dv);
    if (length > 0.0f)
    {
        // The normal to the locus that points up in v, towards green.
        float nu = -dv / length;
        float nv = du / length;
        if (nv < 0.0f)
        {
            nu = -nu;
            nv = -nv;
        }
        const float shift = 0.05f * std::clamp(tint, -1.0f, 1.0f);
        uv[0] += nu * shift;
        uv[1] += nv * shift;
    }
    const float d = 2.0f * uv[0] - 8.0f * uv[1] + 4.0f;
    const float x = 3.0f * uv[0] / d;
    const float y = 2.0f * uv[1] / d;
    return {x / y, 1.0f, (1.0f - x - y) / y};
}

/// The matrix that turns `temperature` and `tint` into the neutral white,
/// in linear sRGB, with a Bradford adaptation.
[[nodiscard]] Matrix3 WhiteBalance(float temperature, float tint) noexcept
{
    constexpr Matrix3 toXyz{{{0.4124564f, 0.3575761f, 0.1804375f},
                             {0.2126729f, 0.7151522f, 0.0721750f},
                             {0.0193339f, 0.1191920f, 0.9503041f}}};
    constexpr Matrix3 fromXyz{{{3.2404542f, -1.5371385f, -0.4985314f},
                               {-0.9692660f, 1.8760108f, 0.0415560f},
                               {0.0556434f, -0.2040259f, 1.0572252f}}};
    constexpr Matrix3 bradford{
        {{0.8951f, 0.2664f, -0.1614f}, {-0.7502f, 1.7135f, 0.0367f}, {0.0389f, -0.0685f, 1.0296f}}};
    constexpr Matrix3 fromBradford{{{0.9869929f, -0.1470543f, 0.1599627f},
                                    {0.4323053f, 0.5183603f, 0.0492912f},
                                    {-0.0085287f, 0.0400428f, 0.9684867f}}};
    const auto source = Apply(bradford, WhiteXyz(temperature, tint));
    const auto target = Apply(bradford, WhiteXyz(kNeutralTemperature, 0.0f));
    Matrix3 scale{};
    for (std::size_t i = 0; i < 3u; ++i)
        scale[i][i] = source[i] > 0.0f ? target[i] / source[i] : 1.0f;
    return Multiply(fromXyz, Multiply(fromBradford, Multiply(scale, Multiply(bradford, toXyz))));
}

/// Fills the grading part of `constants` from `grading`; `lookTable` is
/// whether a look table is bound.
void FillGrading(ToneMapConstants& constants,
                 const Scene::ColorGradingData& grading,
                 bool lookTable) noexcept
{
    const auto finite = [](float value, float fallback, float low, float high) {
        return std::isfinite(value) ? std::clamp(value, low, high) : fallback;
    };
    const auto balance = WhiteBalance(
        finite(grading.temperature, kNeutralTemperature, 1500.0f, 15000.0f),
        finite(grading.tint, 0.0f, -1.0f, 1.0f));
    for (std::size_t r = 0; r < 3u; ++r)
        constants.balance[r] = {balance[r][0], balance[r][1], balance[r][2], 0.0f};
    constants.grade = {1.0f,
                       finite(grading.saturation, 1.0f, 0.0f, 4.0f),
                       finite(grading.contrast, 1.0f, 0.1f, 4.0f),
                       lookTable ? finite(grading.lookTableIntensity, 0.0f, 0.0f, 1.0f) : 0.0f};
    const auto channels =
        [&](const ::SagaEngine::Math::Vec3& v, float fallback, float low, float high) {
            return GpuFloat4{finite(v.x, fallback, low, high),
                             finite(v.y, fallback, low, high),
                             finite(v.z, fallback, low, high),
                             0.0f};
        };
    constants.slope = channels(grading.slope, 1.0f, 0.0f, 16.0f);
    constants.offset = channels(grading.offset, 0.0f, -1.0f, 1.0f);
    constants.power = channels(grading.power, 1.0f, 0.1f, 10.0f);
}

[[nodiscard]] Gfx::GraphicsBindingLayoutDesc MakeToneMapLayout()
{
    Gfx::GraphicsBindingLayoutDesc layout{};
    layout.debugName = "ToneMapLayout";

    AddFragmentTextureSlot(layout, kSceneTextureSlot);
    AddFragmentTextureSlot(layout, kBloomTextureSlot);
    AddFragmentTextureSlot(layout, kLookTableSlot);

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

/// Binding set that reads the current HDR scene texture, `bloom`,
/// `exposure` and `lookTable`, or their fallbacks when bloom, auto exposure
/// or the look table do not run.
[[nodiscard]] Gfx::BindingSetHandle BindingSetFor(DiligentBackendState& impl,
                                                  Gfx::TextureHandle bloom,
                                                  Gfx::TextureHandle exposure,
                                                  Gfx::TextureHandle lookTable)
{
    auto& toneMap = impl.toneMap;
    const auto scene = impl.hdrTarget.color;
    if (!bloom.IsValid())
        bloom = toneMap.bloomFallback;
    if (!exposure.IsValid())
        exposure = toneMap.exposureFallback;
    if (!lookTable.IsValid())
        lookTable = toneMap.bloomFallback;
    if (toneMap.bindingSet.IsValid() && Same(toneMap.boundScene, scene) &&
        Same(toneMap.boundBloom, bloom) && Same(toneMap.boundExposure, exposure) &&
        Same(toneMap.boundLookTable, lookTable))
    {
        return toneMap.bindingSet;
    }
    ForgetToneMapInput(impl);

    Gfx::GraphicsBindingSetDesc desc{};
    desc.debugName = "ToneMapInputs";
    desc.layout = toneMap.layout;
    AddFragmentTextureRefs(desc, kSceneTextureSlot, scene, toneMap.sampler);
    AddFragmentTextureRefs(desc, kBloomTextureSlot, bloom, toneMap.sampler);
    AddFragmentTextureRefs(desc, kLookTableSlot, lookTable, toneMap.sampler);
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
        toneMap.boundLookTable = lookTable;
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
    toneMap.boundLookTable = {};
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
    // The look table, when grading is on and the view names a texture the
    // backend holds.
    const auto& grading = post.colorGrading;
    Gfx::TextureHandle lookTable{};
    if (grading.enabled)
    {
        const auto found = impl.textureCache.find(grading.lookTable);
        if (found != impl.textureCache.end())
            lookTable = found->second.texture;
    }
    const auto bindingSet = BindingSetFor(impl, bloom.texture, exposure, lookTable);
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
    if (grading.enabled)
        FillGrading(constants, grading, lookTable.IsValid());
    const bool graded = grading.enabled;
    const bool lookedUp = constants.grade.w > 0.0f;
    const auto extent = impl.graphics->GetSwapchainExtent();
    const auto amount = [](float value) {
        return std::isfinite(value) ? std::clamp(value, 0.0f, 1.0f) : 0.0f;
    };
    constants.lens = {amount(post.lens.vignette),
                      amount(post.lens.grain),
                      kMostChromaticAberration * amount(post.lens.chromaticAberration),
                      extent.height > 0u
                          ? static_cast<float>(extent.width) / static_cast<float>(extent.height)
                          : 1.0f};
    // The grain moves on each frame, through 1024 patterns.
    constants.grain = {
        static_cast<float>(impl.runtime->Status().frameIndex % 1024u) * 7.31f, 0.0f, 0.0f, 0.0f};
    const bool lensed = constants.lens.x > 0.0f || constants.lens.y > 0.0f ||
                        constants.lens.z > 0.0f;

    auto& graph = impl.frameGraph;
    const auto scene = graph.ImportTexture("HdrSceneColor", impl.hdrTarget.color);
    std::vector<RG::RGResourceUsage> inputs{{scene, RG::RGAccess::Read}};
    if (bloom.texture.IsValid())
        inputs.push_back({graph.ImportTexture("Bloom", bloom.texture), RG::RGAccess::Read});
    if (autoExposure)
        inputs.push_back({graph.ImportTexture("Exposure", exposure), RG::RGAccess::Read});
    if (lookedUp)
        inputs.push_back({graph.ImportTexture("LookTable", lookTable), RG::RGAccess::Read});
    const auto output = smaa ? graph.ImportTexture("SmaaColor", smaa->color)
                             : graph.ImportSwapchain();
    const bool toBackBuffer = smaa == nullptr;
    graph.AddPass("ToneMap",
                  inputs,
                  {{output, RG::RGAccess::Write}},
                  [=, &diagnostics = impl.currentFrameDiagnostics](RG::RGPassContext& context) {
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
                      if (commands.BeginRenderPass(pass) && commands.SetViewport(viewport) &&
                          commands.SetPipeline(pipeline) && commands.SetBindingSet(bindingSet) &&
                          commands.SetConstants(kPostConstantsSlot, constants) &&
                          commands.Draw({3u, 1u, 0u, 0u}) && commands.EndRenderPass())
                      {
                          diagnostics.colorGradingApplied += graded ? 1u : 0u;
                          diagnostics.lookTableApplied += lookedUp ? 1u : 0u;
                          diagnostics.lensEffectsApplied += lensed ? 1u : 0u;
                      }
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
