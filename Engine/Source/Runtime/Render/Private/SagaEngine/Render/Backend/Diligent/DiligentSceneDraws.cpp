// SPDX-License-Identifier: MPL-2.0
/// @file DiligentSceneDraws.cpp
/// @brief The scene's opaque, transparent and sky draws on the graphics
///        adapter: their pipelines and binding sets, recording them into a
///        command list, and the render graph that draws them for the camera.

#include "SagaEngine/Core/Profiling/ProfilerMacros.h"
#include "SagaEngine/Render/Backend/Diligent/DiligentSceneDrawsDetail.h"
#include "SagaEngine/Render/Backend/Diligent/DiligentNativeTextureFactory.h"
#include "SagaEngine/Render/Backend/Diligent/DiligentScenePasses.h"

#include <algorithm>
#include <array>
#include <cstring>
#include <memory>
#include <string>
namespace SagaEngine::Render::Backend
{
using namespace DiligentSceneDrawsDetail;

namespace
{

using Impl = DiligentBackendState;

[[nodiscard]] GpuFloat4 F4(float x, float y, float z, float w) noexcept
{
    return {x, y, z, w};
}

[[nodiscard]] Gfx::GraphicsBindingLayoutSlot ConstantsSlot(std::uint32_t slot,
                                                           Gfx::GraphicsShaderStageFlags stages,
                                                           Gfx::GraphicsBindingFrequency frequency,
                                                           std::uint32_t bytes)
{
    Gfx::GraphicsBindingLayoutSlot constants{};
    constants.slot = slot;
    constants.stableId = StableId(slot);
    constants.type = Gfx::GraphicsBindingType::InlineConstants;
    constants.stages = stages;
    constants.frequency = frequency;
    constants.constantBytes = bytes;
    return constants;
}

/// The frame and object constants, the bones for skinned draws, and every
/// texture with its sampler.
[[nodiscard]] Gfx::GraphicsBindingLayoutDesc MakeSceneLayout(std::size_t variant)
{
    const bool skinned = variant == 1u || variant == 2u;
    const bool instanced = variant == 3u;
    constexpr auto kBothStages = Gfx::kGraphicsShaderStageVertex |
                                 Gfx::kGraphicsShaderStageFragment;
    Gfx::GraphicsBindingLayoutDesc layout{};
    layout.debugName = variant == 2u ? "SceneSkinnedMotionLayout"
                       : skinned     ? "SceneSkinnedLayout"
                       : instanced   ? "SceneInstancedLayout"
                                     : "SceneLayout";
    layout.slots.push_back(ConstantsSlot(
        kFrameSlot, kBothStages, Gfx::GraphicsBindingFrequency::Pass, sizeof(GpuFrameConstants)));
    // A batch's vertex shader reads where each draw is from its instances;
    // the object constants it shares are for the pixel shader alone.
    layout.slots.push_back(
        ConstantsSlot(kObjectSlot,
                      instanced ? Gfx::kGraphicsShaderStageFragment : kBothStages,
                      Gfx::GraphicsBindingFrequency::Draw,
                      sizeof(GpuObjectConstants)));
    if (instanced)
    {
        layout.slots.push_back(ConstantsSlot(kInstancesSlot,
                                             Gfx::kGraphicsShaderStageVertex,
                                             Gfx::GraphicsBindingFrequency::Draw,
                                             sizeof(GpuInstanceBatch)));
    }
    if (skinned)
    {
        layout.slots.push_back(ConstantsSlot(kBonesSlot,
                                             Gfx::kGraphicsShaderStageVertex,
                                             Gfx::GraphicsBindingFrequency::Draw,
                                             sizeof(GpuBoneConstants)));
    }
    if (variant == 2u)
    {
        layout.slots.push_back(ConstantsSlot(kPrevBonesSlot,
                                             Gfx::kGraphicsShaderStageVertex,
                                             Gfx::GraphicsBindingFrequency::Draw,
                                             sizeof(GpuBoneConstants)));
    }
    for (std::size_t input = 0; input < kSceneTextureCount; ++input)
    {
        Gfx::GraphicsBindingLayoutSlot texture{};
        texture.slot = TextureSlot(input);
        texture.stableId = StableId(texture.slot);
        texture.type = Gfx::GraphicsBindingType::SampledTexture;
        texture.stages = Gfx::kGraphicsShaderStageFragment;
        texture.frequency = Gfx::GraphicsBindingFrequency::Material;
        if (input < kMaterialTextureCount)
        {
            texture.required = false;
            texture.fallbackPolicy = Gfx::GraphicsBindingFallbackPolicy::OptionalSampledTexture;
        }
        if (ReadWithoutSampler(input))
        {
            layout.slots.push_back(texture);
            continue;
        }
        texture.pairedSamplerSlot = SamplerSlot(input);
        layout.slots.push_back(texture);

        Gfx::GraphicsBindingLayoutSlot sampler{};
        sampler.slot = SamplerSlot(input);
        sampler.stableId = StableId(sampler.slot);
        sampler.type = Gfx::GraphicsBindingType::Sampler;
        sampler.stages = Gfx::kGraphicsShaderStageFragment;
        sampler.frequency = Gfx::GraphicsBindingFrequency::Material;
        layout.slots.push_back(sampler);
    }
    return layout;
}

[[nodiscard]] std::uint32_t TextureBits(const MaterialGPU& material) noexcept
{
    std::uint32_t bits = 0;
    if (material.normalTex != TextureHandle::kInvalid)
        bits |= kObjectHasNormalMap;
    if (material.mraTex != TextureHandle::kInvalid)
        bits |= kObjectHasMRAMap;
    if (material.emissiveTex != TextureHandle::kInvalid)
        bits |= kObjectHasEmissiveMap;
    return bits;
}

[[nodiscard]] Gfx::SamplerHandle CreateSampler(Gfx::IGraphicsBackend& gfx,
                                               const char* name,
                                               Gfx::FilterMode filter,
                                               Gfx::AddressMode address,
                                               std::uint8_t anisotropy,
                                               Gfx::SamplerCompare compare)
{
    Gfx::SamplerDesc desc{};
    desc.debugName = name;
    desc.minFilter = filter;
    desc.magFilter = filter;
    desc.addressU = address;
    desc.addressV = address;
    desc.addressW = address;
    desc.maxAnisotropy = anisotropy;
    desc.compare = compare;
    return gfx.CreateSampler(desc);
}

} // namespace

std::vector<Gfx::VertexAttributeDesc> SceneVertexLayout()
{
    // The 76-byte mesh vertex.
    return {
        {0u, 0u, 0u, Gfx::VertexElementFormat::Float32x3},  // position
        {1u, 0u, 12u, Gfx::VertexElementFormat::Float32x3}, // normal
        {2u, 0u, 24u, Gfx::VertexElementFormat::Float32x3}, // tangent
        {3u, 0u, 36u, Gfx::VertexElementFormat::Float32},   // tangent handedness
        {4u, 0u, 40u, Gfx::VertexElementFormat::Float32x2}, // first UV
        {5u, 0u, 48u, Gfx::VertexElementFormat::Float32x2}, // second UV
        {6u, 0u, 56u, Gfx::VertexElementFormat::Uint8x4},   // bone indices
        {7u, 0u, 60u, Gfx::VertexElementFormat::Float32x4}, // bone weights
    };
}

Gfx::CullMode SceneCullMode(MaterialCullMode mode, bool mirrored) noexcept
{
    switch (mode)
    {
    case MaterialCullMode::None:
        return Gfx::CullMode::None;
    case MaterialCullMode::Front:
        return mirrored ? Gfx::CullMode::Back : Gfx::CullMode::Front;
    case MaterialCullMode::Back:
        break;
    }
    // A mirrored view turns its triangles' winding around, so the culled
    // face swaps too.
    return mirrored ? Gfx::CullMode::Front : Gfx::CullMode::Back;
}

GpuObjectConstants SceneObjectConstants(const DrawRecord& record, bool sampleShadows) noexcept
{
    const MaterialGPU& mat = *record.material;
    const auto& tint = record.item->tint;
    const float emissiveScale = std::max(mat.emissive.w, 0.0f);

    GpuObjectConstants object{};
    Store(object.model, record.item->model);
    Store(object.prevModel, record.item->model);
    object.normalRow0 = record.normalRows.rows[0];
    object.normalRow1 = record.normalRows.rows[1];
    object.normalRow2 = record.normalRows.rows[2];
    object.baseColor = F4(mat.baseColor.x * tint[0],
                          mat.baseColor.y * tint[1],
                          mat.baseColor.z * tint[2],
                          mat.baseColor.w * tint[3]);
    object.emissive = F4(mat.emissive.x * emissiveScale,
                         mat.emissive.y * emissiveScale,
                         mat.emissive.z * emissiveScale,
                         0.0f);
    object.material = F4(mat.metallic, mat.roughness, mat.normalScale, mat.alphaCutoff);
    if (mat.shadingModel == OpaqueShadingModel::LitPBR)
        object.clearCoat = F4(mat.clearCoat, mat.clearCoatRoughness, 0.0f, 0.0f);
    if (const auto* surface = record.item->surface)
    {
        const auto mix = [](float& value, float other, float share) {
            value += (other - value) * share;
        };
        mix(object.emissive.x, surface->emissive[0], surface->emissiveShare);
        mix(object.emissive.y, surface->emissive[1], surface->emissiveShare);
        mix(object.emissive.z, surface->emissive[2], surface->emissiveShare);
        mix(object.material.x, surface->metallic, surface->metallicShare);
        mix(object.material.y, surface->roughness, surface->roughnessShare);
        if (mat.shadingModel == OpaqueShadingModel::LitPBR)
        {
            mix(object.clearCoat.x, surface->clearCoat, surface->clearCoatShare);
            mix(object.clearCoat.y, surface->clearCoatRoughness, surface->clearCoatRoughnessShare);
        }
    }
    const bool decals = mat.receivesDecals && mat.renderQueue < MaterialRenderQueue::Transparent;
    const std::uint32_t bits = TextureBits(mat) |
                               (IsLit(mat.shadingModel) && mat.receivesShadows
                                    ? kObjectReceivesLocalShadows
                                    : 0u) |
                               (decals ? kObjectReceivesDecals : 0u);
    object.flags = F4(ShadingModelId(mat.shadingModel),
                      sampleShadows ? 1.0f : 0.0f,
                      static_cast<float>(mat.renderQueue),
                      static_cast<float>(bits));
    return object;
}

std::size_t SceneBatchLength(const std::vector<DrawRecord>& records,
                             std::size_t first,
                             bool instancing) noexcept
{
    const DrawRecord& lead = records[first];
    if (!instancing || lead.skinned)
        return 1u;
    const auto& tint = lead.item->tint;
    // One call gives all its draws the same surface.
    const auto* surface = lead.item->surface;
    std::size_t next = first + 1u;
    for (; next < records.size() && next - first < kSceneInstancesPerDraw; ++next)
    {
        const DrawRecord& record = records[next];
        if (record.skinned || &record.Geometry() != &lead.Geometry() ||
            record.material != lead.material || !std::equal(tint, tint + 4, record.item->tint))
            break;
        const auto* other = record.item->surface;
        if (other != surface && (!other || !surface || !(*other == *surface)))
            break;
    }
    return next - first;
}

GpuInstanceConstants SceneInstanceConstants(const DrawRecord& record) noexcept
{
    GpuInstanceConstants instance{};
    Store(instance.model, record.item->model);
    Store(instance.prevModel, record.item->model);
    instance.normalRow0 = record.normalRows.rows[0];
    instance.normalRow1 = record.normalRows.rows[1];
    instance.normalRow2 = record.normalRows.rows[2];
    return instance;
}

void FillSceneBones(GpuBoneConstants& bones, const Scene::DrawItem& item) noexcept
{
    // boneCount is a uint8 (up to 255); the palette holds kSceneMaxBones.
    const std::uint32_t count = std::min<std::uint32_t>(item.boneCount, kSceneMaxBones);
    std::memcpy(bones.bones, item.boneMatrices, count * sizeof(GpuFloat4x4));
    std::memset(&bones.bones[count], 0, (kSceneMaxBones - count) * sizeof(GpuFloat4x4));
}

bool CreateSceneDrawResources(Impl& impl)
{
    if (!impl.graphics || !CreateSceneShaders(impl))
        return false;
    auto& gfx = *impl.graphics;
    auto& draws = impl.sceneDraws;

    for (std::size_t variant = 0; variant < draws.layouts.size(); ++variant)
        draws.layouts[variant] = gfx.CreateBindingLayout(MakeSceneLayout(variant));

    Gfx::GraphicsBindingLayoutDesc skyLayout{};
    skyLayout.debugName = "SkyLayout";
    skyLayout.slots.push_back(ConstantsSlot(kFrameSlot,
                                            Gfx::kGraphicsShaderStageFragment,
                                            Gfx::GraphicsBindingFrequency::Pass,
                                            sizeof(GpuFrameConstants)));
    Gfx::GraphicsBindingLayoutSlot skyFog{};
    skyFog.slot = kSkyFogSlot;
    skyFog.stableId = StableId(kSkyFogSlot);
    skyFog.type = Gfx::GraphicsBindingType::SampledTexture;
    skyFog.stages = Gfx::kGraphicsShaderStageFragment;
    skyFog.frequency = Gfx::GraphicsBindingFrequency::Pass;
    skyFog.pairedSamplerSlot = kSkyFogSamplerSlot;
    skyLayout.slots.push_back(skyFog);
    Gfx::GraphicsBindingLayoutSlot skyFogSampler = skyFog;
    skyFogSampler.slot = kSkyFogSamplerSlot;
    skyFogSampler.stableId = StableId(kSkyFogSamplerSlot);
    skyFogSampler.type = Gfx::GraphicsBindingType::Sampler;
    skyFogSampler.pairedSamplerSlot = Gfx::kInvalidGraphicsBindingSlot;
    skyLayout.slots.push_back(skyFogSampler);
    draws.skyLayout = gfx.CreateBindingLayout(skyLayout);

    draws.materialSampler = CreateSampler(gfx,
                                          "SceneMaterialSampler",
                                          Gfx::FilterMode::Linear,
                                          Gfx::AddressMode::Repeat,
                                          8u,
                                          Gfx::SamplerCompare::None);
    // Hardware depth comparison with bilinear filtering: each tap returns
    // the lit share of a 2x2 texel footprint instead of a hard 0 or 1.
    draws.shadowSampler = CreateSampler(gfx,
                                        "SceneShadowSampler",
                                        Gfx::FilterMode::Linear,
                                        Gfx::AddressMode::ClampToEdge,
                                        1u,
                                        Gfx::SamplerCompare::LessEqual);
    draws.environmentSampler = CreateSampler(gfx,
                                             "SceneEnvironmentSampler",
                                             Gfx::FilterMode::Linear,
                                             Gfx::AddressMode::ClampToEdge,
                                             1u,
                                             Gfx::SamplerCompare::None);

    Gfx::TextureDesc fallback{};
    fallback.debugName = "DirectionalShadowFallback";
    fallback.width = 1u;
    fallback.height = 1u;
    fallback.dimension = Gfx::TextureDimension::Texture2DArray;
    fallback.format = Gfx::ResourceFormat::Depth32Float;
    fallback.usage = Gfx::TextureUsageFlags::DepthStencil | Gfx::TextureUsageFlags::Sampled;
    draws.shadowFallback = gfx.CreateTexture(fallback);

    Gfx::TextureDesc visible{};
    visible.debugName = "AmbientOcclusionFallback";
    visible.format = Gfx::ResourceFormat::R8Uint;
    visible.usage = Gfx::TextureUsageFlags::Sampled;
    const std::uint8_t fullVisibility = 255u;
    Gfx::GraphicsDataView visibleData{};
    visibleData.data = &fullVisibility;
    visibleData.sizeBytes = 1u;
    draws.ambientOcclusionFallback = gfx.CreateTexture(visible, visibleData);
    visible.debugName = "ContactShadowFallback";
    visible.format = Gfx::ResourceFormat::R8Unorm;
    draws.contactShadowFallback = gfx.CreateTexture(visible, visibleData);

    // Only storage textures may be volumes; this one is never written.
    Gfx::TextureDesc noFog{};
    noFog.debugName = "VolumetricFogFallback";
    noFog.dimension = Gfx::TextureDimension::Texture3D;
    noFog.format = Gfx::ResourceFormat::Rgba16Float;
    noFog.usage = Gfx::TextureUsageFlags::Storage | Gfx::TextureUsageFlags::Sampled;
    draws.volumetricFogFallback = gfx.CreateTexture(noFog);

    // Bound only while no decal has a picture, so nothing reads it; a
    // texture array with data cannot be made, and one that is never written
    // must be one that could be.
    Gfx::TextureDesc noDecals{};
    noDecals.debugName = "DecalPictureFallback";
    noDecals.dimension = Gfx::TextureDimension::Texture2DArray;
    noDecals.format = Gfx::ResourceFormat::Rgba8Unorm;
    noDecals.usage = Gfx::TextureUsageFlags::RenderTarget | Gfx::TextureUsageFlags::Sampled;
    draws.decalFallback = gfx.CreateTexture(noDecals);

    const bool ok = draws.layouts[0].IsValid() && draws.layouts[1].IsValid() &&
                    draws.layouts[2].IsValid() && draws.layouts[3].IsValid() &&
                    draws.skyLayout.IsValid() && draws.materialSampler.IsValid() &&
                    draws.shadowSampler.IsValid() && draws.environmentSampler.IsValid() &&
                    draws.shadowFallback.IsValid() && draws.ambientOcclusionFallback.IsValid() &&
                    draws.contactShadowFallback.IsValid() &&
                    draws.volumetricFogFallback.IsValid() && draws.decalFallback.IsValid();
    if (!ok)
    {
        LOG_CAT_ERROR(Render, "Scene draws: failed to create layouts, samplers or fallbacks");
        DestroySceneDrawResources(impl);
    }
    return ok;
}

void ForgetSceneMaterial(Impl& impl, MaterialGPU& material) noexcept
{
    for (auto& entry : material.sceneSets)
    {
        if (impl.graphics && entry.set.IsValid())
            impl.graphics->DestroyBindingSet(entry.set);
        entry = {};
    }
}

void DestroySceneDrawResources(Impl& impl) noexcept
{
    for (auto& [id, material] : impl.materialCache)
    {
        (void)id;
        ForgetSceneMaterial(impl, material);
    }
    auto& draws = impl.sceneDraws;
    if (impl.graphics)
    {
        auto& gfx = *impl.graphics;
        for (const auto& entry : draws.pipelines)
        {
            if (entry.handle.IsValid())
                gfx.DestroyPipeline(entry.handle);
        }
        if (draws.skySet.IsValid())
            gfx.DestroyBindingSet(draws.skySet);
        for (const auto layout : {draws.layouts[0],
                                  draws.layouts[1],
                                  draws.layouts[2],
                                  draws.layouts[3],
                                  draws.skyLayout})
        {
            if (layout.IsValid())
                gfx.DestroyBindingLayout(layout);
        }
        for (const auto sampler :
             {draws.materialSampler, draws.shadowSampler, draws.environmentSampler})
        {
            if (sampler.IsValid())
                gfx.DestroySampler(sampler);
        }
        for (const auto texture : {draws.shadowFallback,
                                   draws.ambientOcclusionFallback,
                                   draws.contactShadowFallback,
                                   draws.volumetricFogFallback,
                                   draws.decalFallback})
        {
            if (texture.IsValid())
                gfx.DestroyTexture(texture);
        }
        for (const auto shader : {draws.skyPS,
                                  draws.fullscreenVS,
                                  draws.scenePS,
                                  draws.sceneReflectionInputsPS,
                                  draws.skinnedVS,
                                  draws.staticVS,
                                  draws.motionVS[0],
                                  draws.motionVS[1],
                                  draws.instancedVS[0],
                                  draws.instancedVS[1],
                                  draws.motionPS[0],
                                  draws.motionPS[1]})
        {
            if (shader.IsValid())
                gfx.DestroyShader(shader);
        }
    }
    draws = {};
}

} // namespace SagaEngine::Render::Backend
