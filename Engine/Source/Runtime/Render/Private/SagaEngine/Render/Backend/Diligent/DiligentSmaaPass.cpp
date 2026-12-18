// SPDX-License-Identifier: MPL-2.0
/// @file DiligentSmaaPass.cpp
/// @brief SMAA 1x edge smoothing as three render graph passes after tone
///        mapping: edges, blend weights, then neighbourhood blending into the
///        back buffer. The shader and its lookup tables are the unmodified
///        upstream SMAA files under Vendor/SMAA (MIT).

#include "SagaEngine/Core/Profiling/ProfilerMacros.h"
#include "SagaEngine/Render/Backend/Diligent/DiligentRenderBackendPrivate.h"

#include "DiligentSmaaShaders.inl"
// Generated at configure time from Vendor/SMAA/SMAA.hlsl (kSmaaShaderText).
#include "SagaEngine/Render/Smaa/SmaaShaderText.inl"
// Upstream lookup tables: areaTexBytes (RG8) and searchTexBytes (R8).
#include <cstddef>

#include "Textures/AreaTex.h"
#include "Textures/SearchTex.h"

namespace SagaEngine::Render::Backend
{

namespace
{

// Binding slots. Each texture slot N has its sampler in N + 1, which the
// shader reads as SagaTextureN_sampler. Constants sit in slot 7 everywhere.
constexpr std::uint32_t kFirstTextureSlot = 0u;
constexpr std::uint32_t kSecondTextureSlot = 2u;
constexpr std::uint32_t kThirdTextureSlot = 4u;
constexpr std::uint32_t kConstantsSlot = 7u;

/// Mirrors cbuffer SagaConstants7 of every SMAA shader.
struct SmaaConstants
{
    GpuFloat4 metrics{}; ///< 1 / width, 1 / height, width, height
    GpuFloat4 options{}; ///< x: 1 when the colour input holds linear values
};

[[nodiscard]] std::size_t PresetIndex(Quality::SmaaPreset preset) noexcept
{
    return std::min<std::size_t>(static_cast<std::size_t>(preset), kSmaaPresetCount - 1u);
}

[[nodiscard]] const char* PresetDefine(Quality::SmaaPreset preset) noexcept
{
    switch (preset)
    {
    case Quality::SmaaPreset::Low:
        return "#define SMAA_PRESET_LOW 1\n";
    case Quality::SmaaPreset::Medium:
        return "#define SMAA_PRESET_MEDIUM 1\n";
    case Quality::SmaaPreset::High:
        return "#define SMAA_PRESET_HIGH 1\n";
    case Quality::SmaaPreset::Ultra:
        break;
    }
    return "#define SMAA_PRESET_ULTRA 1\n";
}

[[nodiscard]] std::string_view SmaaSource() noexcept
{
    // The generated array ends with a zero byte that is not part of the file.
    return {reinterpret_cast<const char*>(kSmaaShaderText), sizeof(kSmaaShaderText) - 1u};
}

enum class SmaaStage : std::uint8_t
{
    Vertex,
    Pixel,
};

/// Puts one SMAA shader together: preset, prelude, the upstream source with
/// only the stage it needs, then the entry point.
[[nodiscard]] Gfx::ShaderHandle CompileSmaaShader(Gfx::IGraphicsBackend& gfx,
                                                  const char* name,
                                                  SmaaStage stage,
                                                  const char* preset,
                                                  const char* passPrelude,
                                                  const char* entry)
{
    const bool vertex = stage == SmaaStage::Vertex;
    std::string source;
    source.reserve(SmaaSource().size() + 4096u);
    source += preset;
    source += SmaaShaders::kSmaaPrelude;
    source += passPrelude;
    source += vertex ? "#define SMAA_INCLUDE_VS 1\n#define SMAA_INCLUDE_PS 0\n"
                     : "#define SMAA_INCLUDE_VS 0\n#define SMAA_INCLUDE_PS 1\n";
    source += SmaaSource();
    source += "\n";
    source += entry;

    Gfx::ShaderDesc desc{};
    desc.debugName = name;
    desc.sourceIdentity = std::string("SagaEngine/Render/") + name;
    desc.stage = vertex ? Gfx::ShaderStage::Vertex : Gfx::ShaderStage::Fragment;
    desc.source = std::move(source);
    return gfx.CreateShader(desc);
}

void AddTextureSlot(Gfx::GraphicsBindingLayoutDesc& layout, std::uint32_t slot)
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

/// Layout with `textureCount` texture and sampler pairs from slot 0, and the
/// constants both stages read.
[[nodiscard]] Gfx::GraphicsBindingLayoutDesc MakeLayout(const char* name,
                                                        std::uint32_t textureCount)
{
    Gfx::GraphicsBindingLayoutDesc layout{};
    layout.debugName = name;
    for (std::uint32_t index = 0; index < textureCount; ++index)
        AddTextureSlot(layout, index * 2u);

    Gfx::GraphicsBindingLayoutSlot constants{};
    constants.slot = kConstantsSlot;
    constants.stableId = kConstantsSlot + 1u;
    constants.type = Gfx::GraphicsBindingType::InlineConstants;
    constants.stages = Gfx::kGraphicsShaderStageVertex | Gfx::kGraphicsShaderStageFragment;
    constants.frequency = Gfx::GraphicsBindingFrequency::Pass;
    constants.constantBytes = sizeof(SmaaConstants);
    layout.slots.push_back(constants);
    return layout;
}

void AddTextureRefs(Gfx::GraphicsBindingSetDesc& desc,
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

/// Pipeline for one fullscreen SMAA pass. Without a depth format it draws
/// with no depth attachment.
[[nodiscard]] Gfx::PipelineHandle CreateFullscreenPipeline(Gfx::IGraphicsBackend& gfx,
                                                           const char* name,
                                                           Gfx::ShaderHandle vs,
                                                           Gfx::ShaderHandle ps,
                                                           Gfx::BindingLayoutHandle layout,
                                                           Gfx::ResourceFormat colorFormat,
                                                           bool composite)
{
    Gfx::PipelineDesc desc{};
    desc.debugName = name;
    desc.vertexShader = vs;
    desc.fragmentShader = ps;
    desc.colorFormat = colorFormat;
    desc.depthFormat = Gfx::ResourceFormat::Unknown;
    desc.depthTest = false;
    desc.depthWrite = false;
    desc.cullMode = Gfx::CullMode::None;
    desc.alphaBlend = composite;
    desc.bindingLayout = layout;
    return gfx.CreatePipeline(desc);
}

/// Expands an upstream table to RGBA8, the narrowest colour format the
/// graphics adapter offers; SMAA reads only the channels it was stored in.
[[nodiscard]] Gfx::TextureHandle CreateLookupTexture(Gfx::IGraphicsBackend& gfx,
                                                     const char* name,
                                                     const unsigned char* bytes,
                                                     std::uint32_t width,
                                                     std::uint32_t height,
                                                     std::uint32_t channels)
{
    std::vector<std::uint8_t> rgba(static_cast<std::size_t>(width) * height * 4u, 0u);
    for (std::size_t texel = 0; texel < static_cast<std::size_t>(width) * height; ++texel)
    {
        for (std::uint32_t channel = 0; channel < channels; ++channel)
            rgba[texel * 4u + channel] = bytes[texel * channels + channel];
    }

    Gfx::TextureDesc desc{};
    desc.debugName = name;
    desc.width = width;
    desc.height = height;
    desc.format = Gfx::ResourceFormat::Rgba8Unorm;
    desc.usage = Gfx::TextureUsageFlags::Sampled;
    Gfx::GraphicsDataView data{};
    data.data = rgba.data();
    data.sizeBytes = rgba.size();
    data.rowPitchBytes = width * 4u;
    return gfx.CreateTexture(desc, data);
}

/// Shaders, layouts, samplers and lookup tables that do not depend on the
/// preset or the back buffer. Made the first time SMAA runs.
[[nodiscard]] bool EnsureSharedResources(DiligentBackendState& impl)
{
    auto& smaa = impl.smaa;
    if (smaa.sharedReady)
        return true;
    if (smaa.sharedFailed)
        return false;

    auto& gfx = *impl.graphics;
    // Neighbourhood blending does not depend on the preset.
    const char* anyPreset = PresetDefine(Quality::SmaaPreset::High);
    smaa.blendVS = CompileSmaaShader(gfx,
                                     "SMAA Blend VS",
                                     SmaaStage::Vertex,
                                     anyPreset,
                                     SmaaShaders::kPlainPrelude,
                                     SmaaShaders::kBlendVS);
    smaa.blendPS = CompileSmaaShader(gfx,
                                     "SMAA Blend PS",
                                     SmaaStage::Pixel,
                                     anyPreset,
                                     SmaaShaders::kPlainPrelude,
                                     SmaaShaders::kBlendPS);

    smaa.edgeLayout = gfx.CreateBindingLayout(MakeLayout("SmaaEdgeLayout", 1u));
    smaa.weightLayout = gfx.CreateBindingLayout(MakeLayout("SmaaWeightLayout", 3u));
    smaa.blendLayout = gfx.CreateBindingLayout(MakeLayout("SmaaBlendLayout", 2u));

    Gfx::SamplerDesc linear{};
    linear.debugName = "SmaaLinearSampler";
    smaa.linearSampler = gfx.CreateSampler(linear);
    Gfx::SamplerDesc point{};
    point.debugName = "SmaaPointSampler";
    point.minFilter = Gfx::FilterMode::Nearest;
    point.magFilter = Gfx::FilterMode::Nearest;
    smaa.pointSampler = gfx.CreateSampler(point);

    smaa.areaTexture = CreateLookupTexture(
        gfx, "SmaaAreaTex", areaTexBytes, AREATEX_WIDTH, AREATEX_HEIGHT, 2u);
    smaa.searchTexture = CreateLookupTexture(
        gfx, "SmaaSearchTex", searchTexBytes, SEARCHTEX_WIDTH, SEARCHTEX_HEIGHT, 1u);

    smaa.sharedReady = smaa.blendVS.IsValid() && smaa.blendPS.IsValid() &&
                       smaa.edgeLayout.IsValid() && smaa.weightLayout.IsValid() &&
                       smaa.blendLayout.IsValid() && smaa.linearSampler.IsValid() &&
                       smaa.pointSampler.IsValid() && smaa.areaTexture.IsValid() &&
                       smaa.searchTexture.IsValid();
    if (!smaa.sharedReady)
    {
        // Remembered, so a device that cannot build SMAA is not asked again
        // every frame; the frame is tone mapped without it.
        LOG_CAT_ERROR(Render, "SMAA: failed to create shaders, layouts or lookup tables");
        smaa.sharedFailed = true;
    }
    return smaa.sharedReady;
}

/// Edge and weight shaders and pipelines of one preset, made when the
/// preset is first used.
[[nodiscard]] const SmaaResources::PresetPipelines* EnsurePreset(DiligentBackendState& impl,
                                                                 Quality::SmaaPreset preset)
{
    auto& entry = impl.smaa.presets[PresetIndex(preset)];
    if (entry.ready)
        return &entry;
    if (entry.failed)
        return nullptr;

    auto& gfx = *impl.graphics;
    const char* define = PresetDefine(preset);
    entry.edgeVS = CompileSmaaShader(gfx,
                                     "SMAA Edge VS",
                                     SmaaStage::Vertex,
                                     define,
                                     SmaaShaders::kEdgePrelude,
                                     SmaaShaders::kEdgeVS);
    entry.edgePS = CompileSmaaShader(gfx,
                                     "SMAA Edge PS",
                                     SmaaStage::Pixel,
                                     define,
                                     SmaaShaders::kEdgePrelude,
                                     SmaaShaders::kEdgePS);
    entry.weightVS = CompileSmaaShader(gfx,
                                       "SMAA Weight VS",
                                       SmaaStage::Vertex,
                                       define,
                                       SmaaShaders::kPlainPrelude,
                                       SmaaShaders::kWeightVS);
    entry.weightPS = CompileSmaaShader(gfx,
                                       "SMAA Weight PS",
                                       SmaaStage::Pixel,
                                       define,
                                       SmaaShaders::kPlainPrelude,
                                       SmaaShaders::kWeightPS);
    if (entry.edgeVS.IsValid() && entry.edgePS.IsValid())
        entry.edgePipeline = CreateFullscreenPipeline(gfx,
                                                      "SmaaEdgePipeline",
                                                      entry.edgeVS,
                                                      entry.edgePS,
                                                      impl.smaa.edgeLayout,
                                                      Gfx::ResourceFormat::Rgba8Unorm,
                                                      false);
    if (entry.weightVS.IsValid() && entry.weightPS.IsValid())
        entry.weightPipeline = CreateFullscreenPipeline(gfx,
                                                        "SmaaWeightPipeline",
                                                        entry.weightVS,
                                                        entry.weightPS,
                                                        impl.smaa.weightLayout,
                                                        Gfx::ResourceFormat::Rgba8Unorm,
                                                        false);

    entry.ready = entry.edgePipeline.IsValid() && entry.weightPipeline.IsValid();
    if (!entry.ready)
    {
        LOG_CAT_ERROR(Render, "SMAA: failed to build the edge or weight pipeline");
        entry.failed = true;
        return nullptr;
    }
    return &entry;
}

[[nodiscard]] Gfx::PipelineHandle FindOrCreateBlendPipeline(DiligentBackendState& impl,
                                                            Gfx::ResourceFormat colorFormat)
{
    auto& smaa = impl.smaa;
    for (const auto& entry : smaa.blendPipelines)
    {
        if (entry.colorFormat == colorFormat)
            return entry.handle;
    }
    // The result is composited over the back buffer like the tone map's.
    const auto pipeline = CreateFullscreenPipeline(*impl.graphics,
                                                   "SmaaBlendPipeline",
                                                   smaa.blendVS,
                                                   smaa.blendPS,
                                                   smaa.blendLayout,
                                                   colorFormat,
                                                   true);
    // A failed format is remembered too, so it is not retried each frame.
    smaa.blendPipelines.push_back({colorFormat, pipeline});
    if (!pipeline.IsValid())
        LOG_CAT_ERROR(Render, "SMAA: blend pipeline creation failed");
    return pipeline;
}

void ReleaseTargets(DiligentBackendState& impl) noexcept
{
    auto& smaa = impl.smaa;
    if (impl.graphics)
    {
        auto& gfx = *impl.graphics;
        for (auto set : {smaa.edgeInputs, smaa.weightInputs, smaa.blendInputs})
        {
            if (set.IsValid())
                gfx.DestroyBindingSet(set);
        }
        for (auto texture : {smaa.color, smaa.edges, smaa.weights})
        {
            if (texture.IsValid())
                gfx.DestroyTexture(texture);
        }
    }
    smaa.edgeInputs = {};
    smaa.weightInputs = {};
    smaa.blendInputs = {};
    smaa.color = {};
    smaa.edges = {};
    smaa.weights = {};
    smaa.width = 0;
    smaa.height = 0;
    smaa.colorFormat = Gfx::ResourceFormat::Unknown;
}

[[nodiscard]] Gfx::TextureHandle CreateTarget(Gfx::IGraphicsBackend& gfx,
                                              const char* name,
                                              Gfx::GraphicsExtent extent,
                                              Gfx::ResourceFormat format)
{
    Gfx::TextureDesc desc{};
    desc.debugName = name;
    desc.width = extent.width;
    desc.height = extent.height;
    desc.format = format;
    desc.usage = Gfx::TextureUsageFlags::RenderTarget | Gfx::TextureUsageFlags::Sampled;
    return gfx.CreateTexture(desc);
}

[[nodiscard]] Gfx::BindingSetHandle CreateInputs(
    Gfx::IGraphicsBackend& gfx,
    const char* name,
    Gfx::BindingLayoutHandle layout,
    std::initializer_list<std::pair<Gfx::TextureHandle, Gfx::SamplerHandle>> inputs)
{
    Gfx::GraphicsBindingSetDesc desc{};
    desc.debugName = name;
    desc.layout = layout;
    std::uint32_t slot = kFirstTextureSlot;
    for (const auto& [texture, sampler] : inputs)
    {
        AddTextureRefs(desc, slot, texture, sampler);
        slot += 2u;
    }
    return gfx.CreateBindingSet(desc);
}

/// Targets at the back buffer size, and the binding sets that read them.
[[nodiscard]] bool EnsureTargets(DiligentBackendState& impl,
                                 Gfx::GraphicsExtent extent,
                                 Gfx::ResourceFormat colorFormat)
{
    auto& smaa = impl.smaa;
    if (smaa.color.IsValid() && smaa.width == extent.width && smaa.height == extent.height &&
        smaa.colorFormat == colorFormat)
    {
        return true;
    }
    ReleaseTargets(impl);

    auto& gfx = *impl.graphics;
    smaa.color = CreateTarget(gfx, "SmaaColor", extent, colorFormat);
    smaa.edges = CreateTarget(gfx, "SmaaEdges", extent, Gfx::ResourceFormat::Rgba8Unorm);
    smaa.weights = CreateTarget(gfx, "SmaaWeights", extent, Gfx::ResourceFormat::Rgba8Unorm);
    if (smaa.color.IsValid() && smaa.edges.IsValid() && smaa.weights.IsValid())
    {
        smaa.edgeInputs = CreateInputs(
            gfx, "SmaaEdgeInputs", smaa.edgeLayout, {{smaa.color, smaa.pointSampler}});
        smaa.weightInputs = CreateInputs(gfx,
                                         "SmaaWeightInputs",
                                         smaa.weightLayout,
                                         {{smaa.edges, smaa.linearSampler},
                                          {smaa.areaTexture, smaa.linearSampler},
                                          {smaa.searchTexture, smaa.linearSampler}});
        smaa.blendInputs = CreateInputs(gfx,
                                        "SmaaBlendInputs",
                                        smaa.blendLayout,
                                        {{smaa.color, smaa.linearSampler},
                                         {smaa.weights, smaa.linearSampler}});
    }
    if (!smaa.edgeInputs.IsValid() || !smaa.weightInputs.IsValid() || !smaa.blendInputs.IsValid())
    {
        LOG_CAT_ERROR(Render, "SMAA: failed to create its targets");
        ReleaseTargets(impl);
        return false;
    }
    smaa.width = extent.width;
    smaa.height = extent.height;
    smaa.colorFormat = colorFormat;
    return true;
}

/// Records one fullscreen SMAA draw into `target`.
void DrawFullscreen(RG::RGPassContext& context,
                    Gfx::TextureHandle target,
                    bool clear,
                    Gfx::GraphicsExtent extent,
                    Gfx::PipelineHandle pipeline,
                    Gfx::BindingSetHandle inputs,
                    const SmaaConstants& constants)
{
    Gfx::GraphicsRenderPassDesc pass{};
    pass.colorCount = 1u;
    pass.colors[0].target = target;
    pass.colors[0].load = clear ? Gfx::GraphicsLoadOp::Clear : Gfx::GraphicsLoadOp::Load;
    pass.colors[0].clearColor = {0.0f, 0.0f, 0.0f, 0.0f};

    Gfx::GraphicsViewport viewport{};
    viewport.width = static_cast<float>(extent.width);
    viewport.height = static_cast<float>(extent.height);

    auto& commands = context.Commands();
    (void)(commands.BeginRenderPass(pass) && commands.SetViewport(viewport) &&
           commands.SetPipeline(pipeline) && commands.SetBindingSet(inputs) &&
           commands.SetConstants(kConstantsSlot, constants) && commands.Draw({3u, 1u, 0u, 0u}) &&
           commands.EndRenderPass());
}

} // namespace

Gfx::ResourceFormat SmaaColorFormatFor(Gfx::ResourceFormat backBuffer) noexcept
{
    switch (backBuffer)
    {
    case Gfx::ResourceFormat::Rgba8Unorm:
    case Gfx::ResourceFormat::Bgra8Unorm:
        return Gfx::ResourceFormat::Rgba8Unorm;
    case Gfx::ResourceFormat::Rgba16Float:
    case Gfx::ResourceFormat::Rgba32Float:
        return Gfx::ResourceFormat::Rgba16Float;
    default:
        break;
    }
    return Gfx::ResourceFormat::Rgba8UnormSrgb;
}

bool PrepareSmaa(DiligentBackendState& impl,
                 Quality::SmaaPreset preset,
                 Gfx::ResourceFormat backBufferFormat,
                 Gfx::GraphicsExtent extent,
                 SmaaFrame& frame)
{
    frame = {};
    if (!impl.graphics || extent.width == 0u || extent.height == 0u || !EnsureSharedResources(impl))
    {
        return false;
    }
    const auto* pipelines = EnsurePreset(impl, preset);
    const auto blendPipeline = FindOrCreateBlendPipeline(impl, backBufferFormat);
    const auto colorFormat = SmaaColorFormatFor(backBufferFormat);
    if (!pipelines || !blendPipeline.IsValid() || !EnsureTargets(impl, extent, colorFormat))
        return false;

    frame.color = impl.smaa.color;
    frame.colorFormat = colorFormat;
    frame.edgePipeline = pipelines->edgePipeline;
    frame.weightPipeline = pipelines->weightPipeline;
    frame.blendPipeline = blendPipeline;
    frame.extent = extent;
    // Plain UNORM keeps what the tone map wrote, which is already display
    // encoded; sRGB and float targets give linear values back.
    frame.linearColor = colorFormat != Gfx::ResourceFormat::Rgba8Unorm;
    return true;
}

void AddSmaaPasses(DiligentBackendState& impl, const SmaaFrame& frame)
{
    const auto& smaa = impl.smaa;
    SmaaConstants constants{};
    const auto width = static_cast<float>(frame.extent.width);
    const auto height = static_cast<float>(frame.extent.height);
    constants.metrics = {1.0f / width, 1.0f / height, width, height};
    constants.options = {frame.linearColor ? 1.0f : 0.0f, 0.0f, 0.0f, 0.0f};

    auto& graph = impl.frameGraph;
    const auto color = graph.ImportTexture("SmaaColor", smaa.color);
    const auto edges = graph.ImportTexture("SmaaEdges", smaa.edges);
    const auto weights = graph.ImportTexture("SmaaWeights", smaa.weights);
    const auto backBuffer = graph.ImportSwapchain();

    graph.AddPass(
        "SmaaEdges",
        {{color, RG::RGAccess::Read}},
        {{edges, RG::RGAccess::Write}},
        [=, pipeline = frame.edgePipeline, inputs = smaa.edgeInputs, extent = frame.extent](
            RG::RGPassContext& context) {
            SAGA_PROFILE_BLOCK("Render::SmaaEdges");
            DrawFullscreen(
                context, context.Texture(edges), true, extent, pipeline, inputs, constants);
        });
    graph.AddPass(
        "SmaaWeights",
        {{edges, RG::RGAccess::Read}},
        {{weights, RG::RGAccess::Write}},
        [=, pipeline = frame.weightPipeline, inputs = smaa.weightInputs, extent = frame.extent](
            RG::RGPassContext& context) {
            SAGA_PROFILE_BLOCK("Render::SmaaWeights");
            DrawFullscreen(
                context, context.Texture(weights), true, extent, pipeline, inputs, constants);
        });
    graph.AddPass(
        "SmaaBlend",
        {{color, RG::RGAccess::Read}, {weights, RG::RGAccess::Read}},
        {{backBuffer, RG::RGAccess::Write}},
        [=,
         pipeline = frame.blendPipeline,
         inputs = smaa.blendInputs,
         extent = frame.extent,
         diagnostics = &impl.currentFrameDiagnostics](RG::RGPassContext& context) {
            SAGA_PROFILE_BLOCK("Render::SmaaBlend");
            DrawFullscreen(
                context, context.Texture(backBuffer), false, extent, pipeline, inputs, constants);
            ++diagnostics->smaaPassExecuted;
        });
}

void DestroySmaaResources(DiligentBackendState& impl) noexcept
{
    ReleaseTargets(impl);
    auto& smaa = impl.smaa;
    if (impl.graphics)
    {
        auto& gfx = *impl.graphics;
        const auto destroyShader = [&gfx](Gfx::ShaderHandle handle) {
            if (handle.IsValid())
                gfx.DestroyShader(handle);
        };
        const auto destroyPipeline = [&gfx](Gfx::PipelineHandle handle) {
            if (handle.IsValid())
                gfx.DestroyPipeline(handle);
        };
        for (const auto& preset : smaa.presets)
        {
            destroyPipeline(preset.edgePipeline);
            destroyPipeline(preset.weightPipeline);
            destroyShader(preset.edgeVS);
            destroyShader(preset.edgePS);
            destroyShader(preset.weightVS);
            destroyShader(preset.weightPS);
        }
        for (const auto& entry : smaa.blendPipelines)
            destroyPipeline(entry.handle);
        destroyShader(smaa.blendVS);
        destroyShader(smaa.blendPS);
        for (auto layout : {smaa.edgeLayout, smaa.weightLayout, smaa.blendLayout})
        {
            if (layout.IsValid())
                gfx.DestroyBindingLayout(layout);
        }
        for (auto sampler : {smaa.linearSampler, smaa.pointSampler})
        {
            if (sampler.IsValid())
                gfx.DestroySampler(sampler);
        }
        for (auto texture : {smaa.areaTexture, smaa.searchTexture})
        {
            if (texture.IsValid())
                gfx.DestroyTexture(texture);
        }
    }
    smaa = {};
}

} // namespace SagaEngine::Render::Backend
