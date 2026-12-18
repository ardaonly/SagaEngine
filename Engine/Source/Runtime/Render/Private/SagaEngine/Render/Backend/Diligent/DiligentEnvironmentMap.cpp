// SPDX-License-Identifier: MPL-2.0
/// @file DiligentEnvironmentMap.cpp
/// @brief Image based lighting from the procedural sky. The sky is drawn
///        into a cube map on the graphics adapter, its mips are made, and
///        two filtered cubes are made from it: GGX prefiltered light for
///        reflections, one roughness per mip, and irradiance for diffuse
///        light. The scene shaders read both.
///
/// The maps follow the sky, not the camera, so they are drawn again only
/// when the sky, the sun, the fog or the quality's size changes.

#include "SagaEngine/Core/Profiling/ProfilerMacros.h"
#include "SagaEngine/Render/Backend/Diligent/DiligentRenderBackendPrivate.h"

#include <bit>
#include <cstring>

#include "DiligentEnvironmentShaders.inl"

namespace SagaEngine::Render::Backend
{

namespace
{

// The source cube is texture slot 0 with its sampler in slot 1; every
// pass reads its constants from slot 2.
constexpr std::uint32_t kSourceSlot = 0u;
constexpr std::uint32_t kSourceSamplerSlot = 1u;
constexpr std::uint32_t kConstantsSlot = 2u;
constexpr std::uint16_t kFaces = 6u;
/// The smallest mip of the specular cube; rougher lobes than its texels
/// would blur only the filtering, not the result.
constexpr std::uint32_t kSmallestSpecularSize = 8u;
constexpr std::uint32_t kIrradianceSize = 32u;
constexpr auto kCubeFormat = Gfx::ResourceFormat::Rgba16Float;

[[nodiscard]] GpuFloat4 F4(const Math::Vec3& v, float w) noexcept
{
    return {v.x, v.y, v.z, w};
}

/// What the sky pass would draw this frame, in the passes' constants.
[[nodiscard]] EnvironmentConstants SkyConstants(const Scene::RenderEnvironmentData& env,
                                                const Scene::RenderLightingData& lighting)
{
    EnvironmentConstants constants{};
    constants.zenith = F4(env.sky.zenithColor, 0.0f);
    constants.horizon = F4(env.sky.horizonColor, 0.0f);
    constants.ground = F4(env.sky.groundColor, 0.0f);
    if (lighting.directionalEnabled)
    {
        // The light travels along its direction; the sun is the other way.
        constants.toSun = F4(-lighting.directional.direction, 1.0f);
        constants.sun = F4(lighting.directional.color * lighting.directional.intensity, 0.0f);
    }
    if (env.fog.enabled)
        constants.fog = F4(env.fog.color, std::clamp(env.fog.maxOpacity, 0.0f, 1.0f));
    return constants;
}

[[nodiscard]] Gfx::ShaderHandle CompileShader(Gfx::IGraphicsBackend& gfx,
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

[[nodiscard]] Gfx::ShaderHandle CompilePixelShader(Gfx::IGraphicsBackend& gfx,
                                                   const char* name,
                                                   const char* body)
{
    std::string source = SkyFunctionsShaderSource();
    source += EnvironmentShaders::kEnvironmentCommon;
    source += body;
    return CompileShader(gfx, name, Gfx::ShaderStage::Fragment, std::move(source));
}

/// The constants, and with `withSource` the source cube and its sampler.
[[nodiscard]] Gfx::GraphicsBindingLayoutDesc MakeLayout(const char* name, bool withSource)
{
    Gfx::GraphicsBindingLayoutDesc layout{};
    layout.debugName = name;
    if (withSource)
    {
        Gfx::GraphicsBindingLayoutSlot texture{};
        texture.slot = kSourceSlot;
        texture.stableId = 1u;
        texture.type = Gfx::GraphicsBindingType::SampledTexture;
        texture.frequency = Gfx::GraphicsBindingFrequency::Pass;
        texture.pairedSamplerSlot = kSourceSamplerSlot;
        layout.slots.push_back(texture);

        Gfx::GraphicsBindingLayoutSlot sampler{};
        sampler.slot = kSourceSamplerSlot;
        sampler.stableId = 2u;
        sampler.type = Gfx::GraphicsBindingType::Sampler;
        sampler.frequency = Gfx::GraphicsBindingFrequency::Pass;
        layout.slots.push_back(sampler);
    }
    Gfx::GraphicsBindingLayoutSlot constants{};
    constants.slot = kConstantsSlot;
    constants.stableId = 3u;
    constants.type = Gfx::GraphicsBindingType::InlineConstants;
    constants.frequency = Gfx::GraphicsBindingFrequency::Draw;
    constants.constantBytes = sizeof(EnvironmentConstants);
    layout.slots.push_back(constants);
    return layout;
}

[[nodiscard]] Gfx::PipelineHandle CreatePipeline(Gfx::IGraphicsBackend& gfx,
                                                 const char* name,
                                                 Gfx::ShaderHandle vs,
                                                 Gfx::ShaderHandle ps,
                                                 Gfx::BindingLayoutHandle layout)
{
    Gfx::PipelineDesc desc{};
    desc.debugName = name;
    desc.vertexShader = vs;
    desc.fragmentShader = ps;
    desc.colorFormat = kCubeFormat;
    desc.depthFormat = Gfx::ResourceFormat::Unknown;
    desc.depthTest = false;
    desc.depthWrite = false;
    desc.cullBackFaces = false;
    desc.bindingLayout = layout;
    return gfx.CreatePipeline(desc);
}

/// Shaders, layouts, pipelines and the sampler, made the first time the
/// maps are needed. A device that cannot build them is not asked again.
[[nodiscard]] bool EnsureShared(DiligentBackendState& impl)
{
    auto& environment = impl.environment;
    if (environment.sharedReady)
        return true;
    if (environment.sharedFailed)
        return false;

    auto& gfx = *impl.graphics;
    environment.vertexShader = CompileShader(
        gfx, "Environment VS", Gfx::ShaderStage::Vertex, FullscreenVertexShaderSource());
    environment.skyShader = CompilePixelShader(gfx,
                                               "Environment Sky PS",
                                               EnvironmentShaders::kSkyFacePS);
    environment.prefilterShader = CompilePixelShader(gfx,
                                                     "Environment Prefilter PS",
                                                     EnvironmentShaders::kPrefilterPS);
    environment.irradianceShader = CompilePixelShader(gfx,
                                                      "Environment Irradiance PS",
                                                      EnvironmentShaders::kIrradiancePS);
    environment.skyLayout = gfx.CreateBindingLayout(MakeLayout("EnvironmentSkyLayout", false));
    environment.filterLayout = gfx.CreateBindingLayout(MakeLayout("EnvironmentFilterLayout", true));

    Gfx::GraphicsBindingSetDesc skyInputs{};
    skyInputs.debugName = "EnvironmentSkyInputs";
    skyInputs.layout = environment.skyLayout;
    environment.skyInputs = gfx.CreateBindingSet(skyInputs);

    Gfx::SamplerDesc sampler{};
    sampler.debugName = "EnvironmentSampler";
    environment.sampler = gfx.CreateSampler(sampler);

    environment.skyPipeline = CreatePipeline(gfx,
                                             "EnvironmentSkyPipeline",
                                             environment.vertexShader,
                                             environment.skyShader,
                                             environment.skyLayout);
    environment.prefilterPipeline = CreatePipeline(gfx,
                                                   "EnvironmentPrefilterPipeline",
                                                   environment.vertexShader,
                                                   environment.prefilterShader,
                                                   environment.filterLayout);
    environment.irradiancePipeline = CreatePipeline(gfx,
                                                    "EnvironmentIrradiancePipeline",
                                                    environment.vertexShader,
                                                    environment.irradianceShader,
                                                    environment.filterLayout);

    environment.sharedReady = environment.skyInputs.IsValid() && environment.sampler.IsValid() &&
                              environment.skyPipeline.IsValid() &&
                              environment.prefilterPipeline.IsValid() &&
                              environment.irradiancePipeline.IsValid();
    if (!environment.sharedReady)
    {
        LOG_CAT_ERROR(Render, "Environment: failed to create shaders, layouts or pipelines");
        environment.sharedFailed = true;
    }
    return environment.sharedReady;
}

[[nodiscard]] Gfx::TextureHandle CreateCube(Gfx::IGraphicsBackend& gfx,
                                            const char* name,
                                            std::uint32_t size,
                                            std::uint32_t mips)
{
    Gfx::TextureDesc desc{};
    desc.debugName = name;
    desc.width = size;
    desc.height = size;
    desc.dimension = Gfx::TextureDimension::Cube;
    desc.arrayLayers = kFaces;
    desc.mipLevels = mips;
    desc.format = kCubeFormat;
    desc.usage = Gfx::TextureUsageFlags::RenderTarget | Gfx::TextureUsageFlags::Sampled;
    return gfx.CreateTexture(desc);
}

[[nodiscard]] Diligent::ITextureView* ShaderView(DiligentBackendState& impl,
                                                 Gfx::TextureHandle texture) noexcept
{
    auto* native = impl.graphics->ResolveNativeTexture(texture);
    return native ? native->GetDefaultView(Diligent::TEXTURE_VIEW_SHADER_RESOURCE) : nullptr;
}

void DestroyMaps(DiligentBackendState& impl) noexcept
{
    auto& environment = impl.environment;
    if (impl.graphics)
    {
        if (environment.filterInputs.IsValid())
            impl.graphics->DestroyBindingSet(environment.filterInputs);
        for (auto texture : {environment.sky, environment.specular, environment.irradiance})
        {
            if (texture.IsValid())
                impl.graphics->DestroyTexture(texture);
        }
    }
    environment.filterInputs = {};
    environment.sky = {};
    environment.specular = {};
    environment.irradiance = {};
    environment.specularSrv = nullptr;
    environment.irradianceSrv = nullptr;
    environment.size = 0;
    environment.specularMips = 0;
    environment.filled = false;
}

/// Cubes of `size` texels a face and the binding set that reads the sky.
[[nodiscard]] bool EnsureMaps(DiligentBackendState& impl, std::uint32_t size)
{
    auto& environment = impl.environment;
    if (environment.size == size && environment.filterInputs.IsValid())
        return true;
    DestroyMaps(impl);

    auto& gfx = *impl.graphics;
    const auto specularMips = static_cast<std::uint32_t>(
        std::bit_width(size / kSmallestSpecularSize));
    environment.sky = CreateCube(gfx, "EnvironmentSky", size, Gfx::FullMipChainLength(size, size));
    environment.specular = CreateCube(gfx, "EnvironmentSpecular", size, specularMips);
    environment.irradiance = CreateCube(gfx, "EnvironmentIrradiance", kIrradianceSize, 1u);

    Gfx::GraphicsBindingSetDesc inputs{};
    inputs.debugName = "EnvironmentFilterInputs";
    inputs.layout = environment.filterLayout;
    Gfx::GraphicsBindingResourceRef texture{};
    texture.slot = kSourceSlot;
    texture.stableId = 1u;
    texture.kind = Gfx::GraphicsResourceKind::Texture;
    texture.handle = environment.sky;
    inputs.resources.push_back(texture);
    Gfx::GraphicsBindingResourceRef sampler{};
    sampler.slot = kSourceSamplerSlot;
    sampler.stableId = 2u;
    sampler.kind = Gfx::GraphicsResourceKind::Sampler;
    sampler.handle = environment.sampler;
    inputs.resources.push_back(sampler);
    if (environment.sky.IsValid())
        environment.filterInputs = gfx.CreateBindingSet(inputs);

    environment.specularSrv = ShaderView(impl, environment.specular);
    environment.irradianceSrv = ShaderView(impl, environment.irradiance);
    if (!environment.filterInputs.IsValid() || !environment.specularSrv ||
        !environment.irradianceSrv)
    {
        LOG_CAT_ERROR(Render, "Environment: failed to create the cube maps");
        DestroyMaps(impl);
        return false;
    }
    environment.size = size;
    environment.specularMips = specularMips;
    return true;
}

/// Records one fullscreen draw into one face of one mip of `target`.
[[nodiscard]] bool DrawFace(Gfx::GraphicsCommandList& list,
                            Gfx::TextureHandle target,
                            std::uint16_t face,
                            std::uint16_t mip,
                            std::uint32_t size,
                            Gfx::PipelineHandle pipeline,
                            Gfx::BindingSetHandle inputs,
                            EnvironmentConstants constants)
{
    Gfx::GraphicsRenderPassDesc pass{};
    pass.colorCount = 1u;
    pass.colors[0].target = target;
    pass.colors[0].load = Gfx::GraphicsLoadOp::DontCare;
    pass.colors[0].mipLevel = mip;
    pass.colors[0].arrayLayer = face;
    const auto texels = std::max(size >> mip, 1u);
    constants.pass.x = static_cast<float>(face);
    return list.BeginRenderPass(pass) &&
           list.SetViewport(
               {0.0f, 0.0f, static_cast<float>(texels), static_cast<float>(texels), 0.0f, 1.0f}) &&
           list.SetScissor({0, 0, texels, texels}) && list.SetPipeline(pipeline) &&
           list.SetBindingSet(inputs) && list.SetConstants(kConstantsSlot, constants) &&
           list.Draw({3u, 1u, 0u, 0u}) && list.EndRenderPass();
}

/// Draws the sky into every face, makes its mips, then filters both maps
/// from it.
[[nodiscard]] bool RecordMaps(const EnvironmentResources& environment,
                              const EnvironmentConstants& sky,
                              Gfx::GraphicsCommandList& list)
{
    const auto size = environment.size;
    EnvironmentConstants constants = sky;
    constants.pass.z = static_cast<float>(size);
    constants.pass.w = static_cast<float>(Gfx::FullMipChainLength(size, size));
    for (std::uint16_t face = 0; face < kFaces; ++face)
    {
        if (!DrawFace(list,
                      environment.sky,
                      face,
                      0u,
                      size,
                      environment.skyPipeline,
                      environment.skyInputs,
                      constants))
            return false;
    }
    if (!list.GenerateMips(environment.sky))
        return false;

    const auto mips = environment.specularMips;
    for (std::uint16_t mip = 0; mip < mips; ++mip)
    {
        constants.pass.y = mips > 1u ? static_cast<float>(mip) / static_cast<float>(mips - 1u)
                                     : 0.0f;
        for (std::uint16_t face = 0; face < kFaces; ++face)
        {
            if (!DrawFace(list,
                          environment.specular,
                          face,
                          mip,
                          size,
                          environment.prefilterPipeline,
                          environment.filterInputs,
                          constants))
                return false;
        }
    }
    for (std::uint16_t face = 0; face < kFaces; ++face)
    {
        if (!DrawFace(list,
                      environment.irradiance,
                      face,
                      0u,
                      kIrradianceSize,
                      environment.irradiancePipeline,
                      environment.filterInputs,
                      constants))
            return false;
    }
    return list.Close();
}

/// A 1x1 black cube, so lit draws always have something bound.
[[nodiscard]] bool EnsureFallback(DiligentBackendState& impl)
{
    auto& environment = impl.environment;
    if (environment.fallbackSrv)
        return true;
    auto& gfx = *impl.graphics;
    if (!environment.fallback.IsValid())
        environment.fallback = CreateCube(gfx, "EnvironmentFallback", 1u, 1u);
    if (!environment.fallback.IsValid())
        return false;

    Gfx::GraphicsCommandList list;
    bool recorded = true;
    for (std::uint16_t face = 0; face < kFaces && recorded; ++face)
    {
        Gfx::GraphicsRenderPassDesc pass{};
        pass.colorCount = 1u;
        pass.colors[0].target = environment.fallback;
        pass.colors[0].load = Gfx::GraphicsLoadOp::Clear;
        pass.colors[0].arrayLayer = face;
        recorded = list.BeginRenderPass(pass) && list.EndRenderPass();
    }
    if (!recorded || !list.Close() || !gfx.Submit(list))
        return false;
    environment.fallbackSrv = ShaderView(impl, environment.fallback);
    return environment.fallbackSrv != nullptr;
}

} // namespace

bool PrepareEnvironment(DiligentBackendState& impl,
                        const Scene::RenderEnvironmentData& env,
                        const Scene::RenderLightingData& lighting)
{
    auto& environment = impl.environment;
    environment.active = false;
    if (!impl.graphics)
        return false;
    (void)EnsureFallback(impl);

    const auto size = impl.quality.applied.reflections.environmentSize;
    if (!env.sky.enabled || size == 0u || !EnsureShared(impl) || !EnsureMaps(impl, size))
        return false;

    const EnvironmentConstants sky = SkyConstants(env, lighting);
    if (environment.filled && std::memcmp(&sky, &environment.source, sizeof(sky)) == 0)
    {
        environment.active = true;
        return true;
    }

    SAGA_PROFILE_BLOCK("Render::EnvironmentMaps");
    Gfx::GraphicsCommandList list;
    if (!RecordMaps(environment, sky, list) || !impl.graphics->Submit(list))
    {
        LOG_CAT_ERROR(Render, "Environment: drawing the cube maps failed");
        environment.filled = false;
        return false;
    }
    environment.source = sky;
    environment.filled = true;
    environment.active = true;
    ++impl.currentFrameDiagnostics.environmentMapUpdates;
    return true;
}

float EnvironmentMipCount(const DiligentBackendState& impl) noexcept
{
    const auto& environment = impl.environment;
    return environment.active ? static_cast<float>(environment.specularMips) : 0.0f;
}

void BindEnvironment(const DiligentBackendState& impl, const SceneBindingVariables& vars)
{
    const auto& environment = impl.environment;
    auto* specular = environment.active ? environment.specularSrv : environment.fallbackSrv;
    auto* irradiance = environment.active ? environment.irradianceSrv : environment.fallbackSrv;
    if (vars.envSpecular && specular)
        vars.envSpecular->Set(specular);
    if (vars.envIrradiance && irradiance)
        vars.envIrradiance->Set(irradiance);
}

void DestroyEnvironmentResources(DiligentBackendState& impl, bool everything) noexcept
{
    DestroyMaps(impl);
    auto& environment = impl.environment;
    environment.active = false;
    if (!everything)
        return;
    if (impl.graphics)
    {
        auto& gfx = *impl.graphics;
        for (auto pipeline : {environment.skyPipeline,
                              environment.prefilterPipeline,
                              environment.irradiancePipeline})
        {
            if (pipeline.IsValid())
                gfx.DestroyPipeline(pipeline);
        }
        if (environment.skyInputs.IsValid())
            gfx.DestroyBindingSet(environment.skyInputs);
        for (auto layout : {environment.skyLayout, environment.filterLayout})
        {
            if (layout.IsValid())
                gfx.DestroyBindingLayout(layout);
        }
        for (auto shader : {environment.vertexShader,
                            environment.skyShader,
                            environment.prefilterShader,
                            environment.irradianceShader})
        {
            if (shader.IsValid())
                gfx.DestroyShader(shader);
        }
        if (environment.sampler.IsValid())
            gfx.DestroySampler(environment.sampler);
        if (environment.fallback.IsValid())
            gfx.DestroyTexture(environment.fallback);
    }
    environment = {};
}

} // namespace SagaEngine::Render::Backend
