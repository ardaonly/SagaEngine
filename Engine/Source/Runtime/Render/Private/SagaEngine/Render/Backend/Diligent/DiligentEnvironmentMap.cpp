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
#include <string>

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

} // namespace

EnvironmentConstants DescribeSky(const Scene::RenderEnvironmentData& env,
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

namespace
{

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
    desc.cullMode = Gfx::CullMode::None;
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

} // namespace

void DestroyFilteredEnvironment(DiligentBackendState& impl, FilteredEnvironment& maps) noexcept
{
    if (impl.graphics)
    {
        if (maps.filterInputs.IsValid())
            impl.graphics->DestroyBindingSet(maps.filterInputs);
        for (auto texture : {maps.source, maps.specular, maps.irradiance})
        {
            if (texture.IsValid())
                impl.graphics->DestroyTexture(texture);
        }
    }
    maps = {};
}

namespace
{

void DestroyMaps(DiligentBackendState& impl) noexcept
{
    auto& environment = impl.environment;
    DestroyFilteredEnvironment(impl, environment.sky);
    DestroyFilteredEnvironment(impl, environment.probe.maps);
    if (impl.graphics && environment.probe.depth.IsValid())
        impl.graphics->DestroyTexture(environment.probe.depth);
    // What the probe sees is the scene's, not the GPU's; it stays for when
    // the probe is drawn again.
    auto items = std::move(environment.probe.items);
    environment.probe = {};
    environment.probe.items = std::move(items);
    environment.filled = false;
}

/// Cubes of `size` texels a face and the binding set that reads the source.
[[nodiscard]] bool EnsureFiltered(DiligentBackendState& impl,
                                  FilteredEnvironment& maps,
                                  std::uint32_t size,
                                  const char* name)
{
    if (maps.size == size && maps.filterInputs.IsValid())
        return true;
    DestroyFilteredEnvironment(impl, maps);

    auto& gfx = *impl.graphics;
    const std::string prefix = name;
    const auto specularMips = static_cast<std::uint32_t>(
        std::bit_width(size / kSmallestSpecularSize));
    maps.source = CreateCube(
        gfx, (prefix + "Source").c_str(), size, Gfx::FullMipChainLength(size, size));
    maps.specular = CreateCube(gfx, (prefix + "Specular").c_str(), size, specularMips);
    maps.irradiance = CreateCube(gfx, (prefix + "Irradiance").c_str(), kIrradianceSize, 1u);

    Gfx::GraphicsBindingSetDesc inputs{};
    inputs.debugName = prefix + "FilterInputs";
    inputs.layout = impl.environment.filterLayout;
    Gfx::GraphicsBindingResourceRef texture{};
    texture.slot = kSourceSlot;
    texture.stableId = 1u;
    texture.kind = Gfx::GraphicsResourceKind::Texture;
    texture.handle = maps.source;
    inputs.resources.push_back(texture);
    Gfx::GraphicsBindingResourceRef sampler{};
    sampler.slot = kSourceSamplerSlot;
    sampler.stableId = 2u;
    sampler.kind = Gfx::GraphicsResourceKind::Sampler;
    sampler.handle = impl.environment.sampler;
    inputs.resources.push_back(sampler);
    if (maps.source.IsValid())
        maps.filterInputs = gfx.CreateBindingSet(inputs);

    maps.specularSrv = ShaderView(impl, maps.specular);
    maps.irradianceSrv = ShaderView(impl, maps.irradiance);
    if (!maps.filterInputs.IsValid() || !maps.specularSrv || !maps.irradianceSrv)
    {
        LOG_CAT_ERROR(Render, "Environment: failed to create the cube maps");
        DestroyFilteredEnvironment(impl, maps);
        return false;
    }
    maps.size = size;
    maps.specularMips = specularMips;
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

/// Makes the source's mips and filters both maps from it. The source must
/// already hold its first mip on every face.
[[nodiscard]] bool RecordFilters(const EnvironmentResources& shared,
                                 const FilteredEnvironment& maps,
                                 Gfx::GraphicsCommandList& list)
{
    if (!list.GenerateMips(maps.source))
        return false;

    const auto size = maps.size;
    EnvironmentConstants constants{};
    constants.pass.z = static_cast<float>(size);
    constants.pass.w = static_cast<float>(Gfx::FullMipChainLength(size, size));
    const auto mips = maps.specularMips;
    for (std::uint16_t mip = 0; mip < mips; ++mip)
    {
        constants.pass.y = mips > 1u ? static_cast<float>(mip) / static_cast<float>(mips - 1u)
                                     : 0.0f;
        for (std::uint16_t face = 0; face < kFaces; ++face)
        {
            if (!DrawFace(list,
                          maps.specular,
                          face,
                          mip,
                          size,
                          shared.prefilterPipeline,
                          maps.filterInputs,
                          constants))
                return false;
        }
    }
    for (std::uint16_t face = 0; face < kFaces; ++face)
    {
        if (!DrawFace(list,
                      maps.irradiance,
                      face,
                      0u,
                      kIrradianceSize,
                      shared.irradiancePipeline,
                      maps.filterInputs,
                      constants))
            return false;
    }
    return true;
}

/// Draws the sky into every face of the sky source, then filters both maps
/// from it.
[[nodiscard]] bool RecordSkyMaps(const EnvironmentResources& environment,
                                 const EnvironmentConstants& sky,
                                 Gfx::GraphicsCommandList& list)
{
    const auto& maps = environment.sky;
    for (std::uint16_t face = 0; face < kFaces; ++face)
    {
        if (!DrawFace(list,
                      maps.source,
                      face,
                      0u,
                      maps.size,
                      environment.skyPipeline,
                      environment.skyInputs,
                      sky))
            return false;
    }
    return RecordFilters(environment, maps, list) && list.Close();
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
    // New cubes start empty, so a new size draws them again.
    if (environment.sky.size != size)
        environment.filled = false;
    if (!env.sky.enabled || size == 0u ||
        !EnsureFilteredEnvironment(impl, environment.sky, size, "EnvironmentSky"))
        return false;

    const EnvironmentConstants sky = DescribeSky(env, lighting);
    if (environment.filled && std::memcmp(&sky, &environment.source, sizeof(sky)) == 0)
    {
        environment.active = true;
        return true;
    }

    SAGA_PROFILE_BLOCK("Render::EnvironmentMaps");
    Gfx::GraphicsCommandList list;
    if (!RecordSkyMaps(environment, sky, list) || !impl.graphics->Submit(list))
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

bool EnsureFilteredEnvironment(DiligentBackendState& impl,
                               FilteredEnvironment& maps,
                               std::uint32_t size,
                               const char* name)
{
    return impl.graphics && EnsureShared(impl) && EnsureFiltered(impl, maps, size, name);
}

bool FilterEnvironment(DiligentBackendState& impl, const FilteredEnvironment& maps)
{
    Gfx::GraphicsCommandList list;
    return RecordFilters(impl.environment, maps, list) && list.Close() &&
           impl.graphics->Submit(list);
}

float EnvironmentMipCount(const DiligentBackendState& impl) noexcept
{
    const auto& environment = impl.environment;
    return environment.active ? static_cast<float>(environment.sky.specularMips) : 0.0f;
}

void BindEnvironment(const DiligentBackendState& impl, const SceneBindingVariables& vars)
{
    const auto& environment = impl.environment;
    auto* specular = environment.active ? environment.sky.specularSrv : environment.fallbackSrv;
    auto* irradiance = environment.active ? environment.sky.irradianceSrv : environment.fallbackSrv;
    if (vars.envSpecular && specular)
        vars.envSpecular->Set(specular);
    if (vars.envIrradiance && irradiance)
        vars.envIrradiance->Set(irradiance);

    const auto& probe = environment.probe;
    auto* probeSpecular = probe.active ? probe.maps.specularSrv : environment.fallbackSrv;
    auto* probeIrradiance = probe.active ? probe.maps.irradianceSrv : environment.fallbackSrv;
    if (vars.probeSpecular && probeSpecular)
        vars.probeSpecular->Set(probeSpecular);
    if (vars.probeIrradiance && probeIrradiance)
        vars.probeIrradiance->Set(probeIrradiance);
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
