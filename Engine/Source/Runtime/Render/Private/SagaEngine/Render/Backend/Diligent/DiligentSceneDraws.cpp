// SPDX-License-Identifier: MPL-2.0
/// @file DiligentSceneDraws.cpp
/// @brief The scene's opaque, transparent and sky draws on the graphics
///        adapter: their pipelines and binding sets, recording them into a
///        command list, and the render graph that draws them for the camera.

#include "SagaEngine/Core/Profiling/ProfilerMacros.h"
#include "SagaEngine/Render/Backend/Diligent/DiligentNativeTextureFactory.h"
#include "SagaEngine/Render/Backend/Diligent/DiligentScenePasses.h"

#include <algorithm>
#include <array>
#include <cstring>
#include <memory>
#include <string>

namespace SagaEngine::Render::Backend
{

namespace
{

using Impl = DiligentBackendState;

// Binding slots. The shaders read the constants as SagaConstants0 to 2 and
// texture i of SceneTextureInputs as SagaTexture(3 + 2i), with its sampler
// in the next slot (DiligentShaders.inl).
constexpr std::uint32_t kFrameSlot = 0u;
constexpr std::uint32_t kObjectSlot = 1u;
constexpr std::uint32_t kBonesSlot = 2u;
constexpr std::uint32_t kFirstTextureSlot = 3u;

/// The material's own textures come first and may be missing: the adapter
/// binds its white texture in their place. The shadow map, the environment
/// cubes, the two visibilities, the fog's grid, the local lights with their
/// clusters and the decals' pictures are always bound, as real maps or
/// fallbacks. The
/// visibilities and the lights are read texel by texel, without a sampler.
constexpr std::size_t kMaterialTextureCount = 4u;
constexpr std::size_t kShadowInput = 4u;
constexpr std::size_t kAmbientOcclusionInput = 9u;
constexpr std::size_t kContactShadowInput = 10u;
constexpr std::size_t kVolumetricFogInput = 11u;
constexpr std::size_t kLocalLightDataInput = 12u;
constexpr std::size_t kLocalLightClusterInput = 13u;
constexpr std::size_t kLocalShadowInput = 14u;
constexpr std::size_t kIrradianceInput = 15u; // red, green and blue
constexpr std::size_t kDecalPictureInput = 18u;
static_assert(kIrradianceInput + 3u == kDecalPictureInput &&
              kDecalPictureInput + 1u == kSceneTextureCount);

[[nodiscard]] constexpr bool ReadWithoutSampler(std::size_t input) noexcept
{
    return input == kAmbientOcclusionInput || input == kContactShadowInput ||
           input == kLocalLightDataInput || input == kLocalLightClusterInput;
}

// The sky reads the fog's grid in slot 1 with its sampler in slot 2.
constexpr std::uint32_t kSkyFogSlot = 1u;
constexpr std::uint32_t kSkyFogSamplerSlot = 2u;

[[nodiscard]] constexpr std::uint32_t TextureSlot(std::size_t input) noexcept
{
    return kFirstTextureSlot + 2u * static_cast<std::uint32_t>(input);
}

// Last frame's bones follow the textures; the skinned motion vertex shader
// reads them as SagaConstants41.
constexpr std::uint32_t kPrevBonesSlot = TextureSlot(kSceneTextureCount);
static_assert(kPrevBonesSlot == 41u);

// A batch's instances come next; the instanced vertex shaders read them as
// SagaConstants42.
constexpr std::uint32_t kInstancesSlot = kPrevBonesSlot + 1u;
static_assert(kInstancesSlot == 42u);
static_assert(sizeof(GpuInstanceBatch) <= Gfx::kMaxGraphicsInlineConstantBytes);

/// Which of SceneDrawResources::layouts, and of a material's sets, a draw
/// uses. Only static draws are batched.
[[nodiscard]] constexpr std::size_t LayoutVariant(bool skinned,
                                                  bool motionVectors,
                                                  bool instanced = false) noexcept
{
    return instanced ? 3u : skinned ? (motionVectors ? 2u : 1u) : 0u;
}

[[nodiscard]] constexpr std::uint32_t SamplerSlot(std::size_t input) noexcept
{
    return TextureSlot(input) + 1u;
}

// Stable ids follow the slots, so a set and its layout agree by either.
[[nodiscard]] constexpr Gfx::GraphicsBindingStableId StableId(std::uint32_t slot) noexcept
{
    return slot + 1u;
}

static_assert(sizeof(GpuFrameConstants) <= Gfx::kMaxGraphicsInlineConstantBytes);
static_assert(sizeof(GpuBoneConstants) <= Gfx::kMaxGraphicsInlineConstantBytes);
static_assert(sizeof(GpuFrameConstants) % 16u == 0u && sizeof(GpuObjectConstants) % 16u == 0u);

[[nodiscard]] bool Same(const Gfx::GraphicsHandle& a, const Gfx::GraphicsHandle& b) noexcept
{
    return a.index == b.index && a.generation == b.generation;
}

void Store(GpuFloat4x4& dst, const ::SagaEngine::Math::Mat4& src) noexcept
{
    std::memcpy(dst.m, src.Data(), sizeof(dst.m));
}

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

[[nodiscard]] Gfx::SamplerHandle SamplerFor(const SceneDrawResources& draws,
                                            std::size_t input) noexcept
{
    if (input < kMaterialTextureCount)
        return draws.materialSampler;
    return input == kShadowInput || input == kLocalShadowInput ? draws.shadowSampler
                                                               : draws.environmentSampler;
}

[[nodiscard]] Gfx::BindingSetHandle MakeMaterialSet(Impl& impl,
                                                    std::size_t variant,
                                                    const SceneTextureInputs& inputs)
{
    const auto& draws = impl.sceneDraws;
    Gfx::GraphicsBindingSetDesc desc{};
    desc.debugName = variant != 0u ? "SceneSkinnedMaterial" : "SceneMaterial";
    desc.layout = draws.layouts[variant];
    for (std::size_t input = 0; input < kSceneTextureCount; ++input)
    {
        if (inputs[input].IsValid())
        {
            Gfx::GraphicsBindingResourceRef texture{};
            texture.slot = TextureSlot(input);
            texture.stableId = StableId(texture.slot);
            texture.kind = Gfx::GraphicsResourceKind::Texture;
            texture.handle = inputs[input];
            desc.resources.push_back(texture);
        }
        if (ReadWithoutSampler(input))
            continue;
        Gfx::GraphicsBindingResourceRef sampler{};
        sampler.slot = SamplerSlot(input);
        sampler.stableId = StableId(sampler.slot);
        sampler.kind = Gfx::GraphicsResourceKind::Sampler;
        sampler.handle = SamplerFor(draws, input);
        desc.resources.push_back(sampler);
    }
    return impl.graphics->CreateBindingSet(desc);
}

/// The adapter texture behind one of a material's textures, invalid when it
/// has none or the texture is gone.
[[nodiscard]] Gfx::TextureHandle AdapterTexture(const Impl& impl, TextureHandle handle) noexcept
{
    if (handle == TextureHandle::kInvalid)
        return {};
    const auto it = impl.textureCache.find(handle);
    return it != impl.textureCache.end() ? it->second.texture : Gfx::TextureHandle{};
}

/// What `material` reads this frame, or false when a map that is always
/// bound has neither a real texture nor a fallback.
[[nodiscard]] bool InputsFor(const Impl& impl,
                             const MaterialGPU& material,
                             SceneTextureInputs& inputs) noexcept
{
    inputs[0] = AdapterTexture(impl, material.albedoTex);
    inputs[1] = AdapterTexture(impl, material.normalTex);
    inputs[2] = AdapterTexture(impl, material.mraTex);
    inputs[3] = AdapterTexture(impl, material.emissiveTex);
    inputs[kShadowInput] = impl.shadow.texture.IsValid() ? impl.shadow.texture
                                                         : impl.sceneDraws.shadowFallback;
    const auto environment = EnvironmentTextures(impl);
    std::copy(environment.begin(), environment.end(), inputs.begin() + kShadowInput + 1u);
    inputs[kAmbientOcclusionInput] = AmbientOcclusionInput(impl);
    inputs[kContactShadowInput] = ContactShadowInput(impl);
    inputs[kVolumetricFogInput] = VolumetricFogInput(impl);
    inputs[kLocalLightDataInput] = LocalLightDataInput(impl);
    inputs[kLocalLightClusterInput] = LocalLightClusterInput(impl);
    const auto localShadows = LocalShadowInput(impl);
    inputs[kLocalShadowInput] = localShadows.IsValid() ? localShadows
                                                       : impl.sceneDraws.shadowFallback;
    const auto irradiance = IrradianceVolumeInputs(impl);
    std::copy(irradiance.begin(), irradiance.end(), inputs.begin() + kIrradianceInput);
    inputs[kDecalPictureInput] = DecalPictureInput(impl);
    return std::all_of(inputs.begin() + kShadowInput,
                       inputs.end(),
                       [](const Gfx::TextureHandle& t) { return t.IsValid(); });
}

/// The material's set for this kind of draw, made again when what it reads
/// changed since it was made.
[[nodiscard]] Gfx::BindingSetHandle MaterialSetFor(Impl& impl,
                                                   MaterialGPU& material,
                                                   std::size_t variant)
{
    SceneTextureInputs inputs{};
    if (!InputsFor(impl, material, inputs))
        return {};
    auto& entry = material.sceneSets[variant];
    const bool current = entry.set.IsValid() &&
                         std::equal(inputs.begin(),
                                    inputs.end(),
                                    entry.inputs.begin(),
                                    [](const auto& a, const auto& b) { return Same(a, b); });
    if (current)
        return entry.set;
    if (entry.set.IsValid())
        impl.graphics->DestroyBindingSet(entry.set);
    entry.set = MakeMaterialSet(impl, variant, inputs);
    entry.inputs = inputs;
    return entry.set;
}

[[nodiscard]] std::string PipelineName(const SceneDrawResources::PipelineKey& key)
{
    if (key.sky)
        return "Sky";
    std::string name = key.skinned ? "SceneSkinned" : "SceneStatic";
    name += key.transparent ? "_blend" : "";
    name += key.depthPrepassed ? "_prepassed" : "";
    name += key.reflectionInputs ? "_reflectionInputs" : "";
    name += key.motionVectors ? "_motion" : "";
    name += key.instanced ? "_instanced" : "";
    name += "_c" + std::to_string(static_cast<int>(key.cullMode));
    return name;
}

[[nodiscard]] Gfx::PipelineHandle FindOrCreatePipeline(Impl& impl,
                                                       const SceneDrawResources::PipelineKey& key)
{
    auto& draws = impl.sceneDraws;
    for (const auto& entry : draws.pipelines)
    {
        if (entry.key == key)
            return entry.handle;
    }

    const bool hasDepth = key.depthFormat != Gfx::ResourceFormat::Unknown;
    Gfx::PipelineDesc desc{};
    desc.debugName = PipelineName(key);
    desc.colorFormat = key.colorFormat;
    desc.depthFormat = key.depthFormat;
    desc.frontCounterClockwise = true;
    if (key.sky)
    {
        // A full-screen triangle on the far plane that fills only what no
        // geometry covered.
        desc.vertexShader = draws.fullscreenVS;
        desc.fragmentShader = draws.skyPS;
        desc.cullMode = Gfx::CullMode::None;
        desc.depthTest = hasDepth;
        desc.depthWrite = false;
        desc.depthCompare = Gfx::DepthCompare::LessEqual;
        desc.bindingLayout = draws.skyLayout;
    }
    else
    {
        auto& instancedVS = draws.instancedVS[key.motionVectors ? 1u : 0u];
        if (key.instanced && !instancedVS.IsValid())
            instancedVS = CreateSceneInstancedShader(impl, key.motionVectors);
        if (key.motionVectors)
        {
            auto& vs = key.instanced ? instancedVS : draws.motionVS[key.skinned ? 1u : 0u];
            auto& ps = draws.motionPS[key.reflectionInputs ? 1u : 0u];
            if (!vs.IsValid() && !key.instanced)
                vs = CreateSceneMotionShader(impl, Gfx::ShaderStage::Vertex, key.skinned);
            if (!ps.IsValid())
                ps = CreateSceneMotionShader(impl,
                                             Gfx::ShaderStage::Fragment,
                                             key.reflectionInputs);
            desc.vertexShader = vs;
            desc.fragmentShader = ps;
        }
        else
        {
            if (key.reflectionInputs && !draws.sceneReflectionInputsPS.IsValid())
                draws.sceneReflectionInputsPS = CreateSceneReflectionInputsShader(impl);
            desc.vertexShader = key.instanced ? instancedVS
                                : key.skinned ? draws.skinnedVS
                                              : draws.staticVS;
            desc.fragmentShader = key.reflectionInputs ? draws.sceneReflectionInputsPS
                                                       : draws.scenePS;
        }
        desc.colorTargetCount = static_cast<std::uint8_t>(1u + (key.reflectionInputs ? 3u : 0u) +
                                                          (key.motionVectors ? 1u : 0u));
        desc.vertexLayout = SceneVertexLayout();
        desc.cullMode = key.cullMode;
        desc.depthTest = hasDepth;
        desc.depthWrite =
            hasDepth && key.writesDepth && !key.transparent && !key.depthPrepassed;
        if (key.depthPrepassed)
            desc.depthCompare = Gfx::DepthCompare::LessEqual;
        desc.alphaBlend = key.transparent;
        desc.bindingLayout =
            draws.layouts[LayoutVariant(key.skinned, key.motionVectors, key.instanced)];
    }
    const auto pipeline = impl.graphics->CreatePipeline(desc);
    // A failed state is remembered too, so it is not retried each frame.
    draws.pipelines.push_back({key, pipeline});
    if (!pipeline.IsValid())
        LOG_CAT_ERROR(Render, ("Failed to create scene pipeline " + desc.debugName).c_str());
    return pipeline;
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

/// The 1x1 shadow fallback holds the far plane. It is cleared once, the
/// first frame it is bound.
[[nodiscard]] bool EnsureShadowFallbackCleared(Impl& impl)
{
    auto& draws = impl.sceneDraws;
    if (draws.shadowFallbackCleared)
        return true;
    Gfx::GraphicsRenderPassDesc pass{};
    pass.depth.target = draws.shadowFallback;
    pass.depth.load = Gfx::GraphicsLoadOp::Clear;
    pass.depth.clearDepth = 1.0f;
    Gfx::GraphicsCommandList list;
    draws.shadowFallbackCleared = list.BeginRenderPass(pass) && list.EndRenderPass() &&
                                  list.Close() && impl.graphics->Submit(list);
    return draws.shadowFallbackCleared;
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
    std::size_t next = first + 1u;
    for (; next < records.size() && next - first < kSceneInstancesPerDraw; ++next)
    {
        const DrawRecord& record = records[next];
        if (record.skinned || &record.Geometry() != &lead.Geometry() ||
            record.material != lead.material || !std::equal(tint, tint + 4, record.item->tint))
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

void RecordSceneDraws(Impl& impl,
                      Gfx::GraphicsCommandList& commands,
                      const std::vector<DrawRecord>& records,
                      const SceneTarget& target,
                      const GpuFrameConstants& frame,
                      bool shadowActive)
{
    auto& diag = impl.currentFrameDiagnostics;
    auto bones = std::make_unique<GpuBoneConstants>();
    auto batch = std::make_unique<GpuInstanceBatch>();
    const bool instancing = impl.quality.applied.geometry.instancing;
    Gfx::PipelineHandle lastPipeline{};
    Gfx::BindingSetHandle lastSet{};

    for (std::size_t first = 0; first < records.size();)
    {
        const auto& record = records[first];
        const auto count = static_cast<std::uint32_t>(SceneBatchLength(records, first, instancing));
        first += count;
        MaterialGPU& mat = *record.material;
        diag.submittedDrawItems += count;

        SceneDrawResources::PipelineKey key{};
        key.skinned = record.skinned;
        key.transparent = IsTransparentQueue(mat.renderQueue);
        key.writesDepth = mat.writesDepth;
        key.depthPrepassed = target.depthPrepassed && !key.transparent;
        key.reflectionInputs = target.reflectionInputs && !key.transparent;
        key.motionVectors = target.motionVectors && !key.transparent;
        key.instanced = count > 1u;
        key.cullMode = SceneCullMode(mat.cullMode, target.mirrored);
        key.colorFormat = target.colorFormat;
        key.depthFormat = target.depthFormat;
        const auto pipeline = FindOrCreatePipeline(impl, key);
        const auto set = pipeline.IsValid() ? MaterialSetFor(impl,
                                                             mat,
                                                             LayoutVariant(record.skinned,
                                                                           key.motionVectors,
                                                                           key.instanced))
                                            : Gfx::BindingSetHandle{};
        if (!set.IsValid())
        {
            diag.rejectedDrawItems += count;
            continue;
        }

        const bool sampleShadows = shadowActive && IsLit(mat.shadingModel) && mat.receivesShadows &&
                                   impl.shadow.texture.IsValid();
        if (sampleShadows)
            diag.shadowSamplingEnabled += count;

        const bool newPipeline = !Same(pipeline, lastPipeline);
        const bool newSet = newPipeline || !Same(set, lastSet);
        bool ok = !newPipeline || commands.SetPipeline(pipeline);
        // A new binding set starts its constants afresh.
        if (ok && newSet)
            ok = commands.SetBindingSet(set) && commands.SetConstants(kFrameSlot, frame);
        // Where the entity was last frame; a draw that was not there, or
        // has no entity, moves only with the camera.
        const auto previousOf = [&](const DrawRecord& draw) -> const EntityMotionHistory* {
            return key.motionVectors
                       ? PreviousMotion(impl, static_cast<std::uint64_t>(draw.item->entity))
                       : nullptr;
        };
        auto object = SceneObjectConstants(record, sampleShadows);
        if (key.instanced)
        {
            const auto* batchRecords = &records[first - count];
            for (std::uint32_t i = 0; i < count; ++i)
            {
                auto& instance = batch->instances[i];
                instance = SceneInstanceConstants(batchRecords[i]);
                if (const auto* previous = previousOf(batchRecords[i]))
                    Store(instance.prevModel, previous->model);
            }
            ok = ok && commands.SetConstants(kInstancesSlot, *batch);
        }
        const EntityMotionHistory* previous = key.instanced ? nullptr : previousOf(record);
        if (previous)
            Store(object.prevModel, previous->model);
        ok = ok && commands.SetConstants(kObjectSlot, object);
        if (ok && record.skinned)
        {
            FillSceneBones(*bones, *record.item);
            ok = commands.SetConstants(kBonesSlot, *bones);
            if (ok && key.motionVectors)
            {
                if (previous && !previous->bones.empty())
                {
                    const std::size_t boneCount = std::min<std::size_t>(
                        previous->bones.size() / 16u, kSceneMaxBones);
                    std::memcpy(bones->bones,
                                previous->bones.data(),
                                boneCount * sizeof(GpuFloat4x4));
                }
                ok = commands.SetConstants(kPrevBonesSlot, *bones);
            }
        }
        if (!ok)
        {
            diag.rejectedDrawItems += count;
            break;
        }
        lastPipeline = pipeline;
        lastSet = set;

        const auto& mesh = record.Geometry();
        const bool indexed = mesh.indexBuffer.IsValid() && mesh.indexCount > 0;
        ok = commands.SetVertexBuffer(mesh.vertexBuffer) &&
             (indexed ? commands.SetIndexBuffer(mesh.indexBuffer) &&
                            commands.DrawIndexed({mesh.indexCount, count, 0u, 0, 0u})
                      : commands.Draw({mesh.vertexCount, count, 0u, 0u}));
        if (!ok)
        {
            diag.rejectedDrawItems += count;
            break;
        }
        diag.mainPassDrawsByLod[record.lod] += count;
        if (key.instanced)
        {
            ++diag.instancedDrawCalls;
            diag.instancedDrawItems += count;
        }
        if (indexed)
        {
            ++diag.indexedDrawCalls;
            diag.lastIndexedIndexCount = mesh.indexCount;
        }
        else
        {
            ++diag.nonIndexedDrawCalls;
        }
        ++diag.mainPassDrawCalls;
        if (key.transparent)
            ++diag.transparentDrawCalls;
    }
}

void RecordSky(Impl& impl,
               Gfx::GraphicsCommandList& commands,
               const SceneTarget& target,
               const GpuFrameConstants& frame)
{
    SceneDrawResources::PipelineKey key{};
    key.sky = true;
    key.colorFormat = target.colorFormat;
    key.depthFormat = target.depthFormat;
    const auto pipeline = FindOrCreatePipeline(impl, key);
    if (!pipeline.IsValid())
        return;
    // The sky's set binds the fog's grid, so it is made again when the grid
    // changes.
    auto& draws = impl.sceneDraws;
    const auto fog = VolumetricFogInput(impl);
    if (!draws.skySet.IsValid() || !Same(draws.skyFogVolume, fog))
    {
        if (draws.skySet.IsValid())
            impl.graphics->DestroyBindingSet(draws.skySet);
        Gfx::GraphicsBindingSetDesc skySet{};
        skySet.debugName = "SkyInputs";
        skySet.layout = draws.skyLayout;
        Gfx::GraphicsBindingResourceRef grid{};
        grid.slot = kSkyFogSlot;
        grid.stableId = StableId(kSkyFogSlot);
        grid.kind = Gfx::GraphicsResourceKind::Texture;
        grid.handle = fog;
        skySet.resources.push_back(grid);
        Gfx::GraphicsBindingResourceRef sampler{};
        sampler.slot = kSkyFogSamplerSlot;
        sampler.stableId = StableId(kSkyFogSamplerSlot);
        sampler.kind = Gfx::GraphicsResourceKind::Sampler;
        sampler.handle = draws.environmentSampler;
        skySet.resources.push_back(sampler);
        draws.skySet = impl.graphics->CreateBindingSet(skySet);
        draws.skyFogVolume = fog;
    }
    if (commands.SetPipeline(pipeline) && commands.SetBindingSet(draws.skySet) &&
        commands.SetConstants(kFrameSlot, frame) && commands.Draw({3u, 1u, 0u, 0u}))
    {
        ++impl.currentFrameDiagnostics.skyPassExecuted;
    }
}

bool PrepareSceneDraws(Impl& impl)
{
    return impl.graphics && impl.sceneDraws.layouts[0].IsValid() &&
           ((impl.shadow.texture.IsValid() && LocalShadowInput(impl).IsValid()) ||
            EnsureShadowFallbackCleared(impl));
}

bool RenderSceneGraph(Impl& impl,
                      const DrawList& list,
                      const SceneTarget& target,
                      const GpuFrameConstants& frame,
                      bool shadowActive,
                      bool drawSky,
                      const ScenePrepasses& prepasses,
                      const Scene::Camera& camera)
{
    if (!PrepareSceneDraws(impl))
        return false;

    auto& graph = impl.frameGraph;
    graph.Clear();
    // The HDR target is cleared here; the back buffer was cleared when the
    // frame began, and its depth comes with it.
    const auto color = target.hdr ? graph.ImportTexture("HdrSceneColor", impl.hdrTarget.color)
                                  : graph.ImportSwapchain();
    const auto depth = target.hdr ? graph.ImportTexture("HdrSceneDepth", impl.hdrTarget.depth)
                                  : color;
    const bool hasDepth = target.depthFormat != Gfx::ResourceFormat::Unknown;
    // The opaque draws also write what screen-space reflections read.
    std::array<RG::RGResourceId, 3> reflectionInputs{};
    if (target.reflectionInputs)
    {
        reflectionInputs = {
            graph.ImportTexture("SceneNormalRoughness", impl.hdrTarget.normalRoughness),
            graph.ImportTexture("SceneReflectionWeight", impl.hdrTarget.reflectionWeight),
            graph.ImportTexture("SceneAmbientReflection", impl.hdrTarget.ambientReflection)};
    }
    // And, for temporal anti-aliasing or motion blur, how far each pixel
    // moved.
    const bool motionVectors = target.motionVectors && prepasses.temporalAA.active;
    const auto velocity = motionVectors
                              ? graph.ImportTexture("SceneVelocity", impl.temporalAA.velocity)
                              : RG::RGResourceId{};
    const auto extent = target.hdr
                            ? Gfx::GraphicsExtent{impl.hdrTarget.width, impl.hdrTarget.height}
                            : impl.graphics->GetSwapchainExtent();

    // Ambient occlusion and contact shadows read the opaque depth before
    // anything is lit, so the depth is drawn on its own first. Without them
    // the graph is the one that ran before GTAO existed.
    const auto& ambientOcclusion = prepasses.ambientOcclusion;
    const auto& contactShadows = prepasses.contactShadows;
    const bool prepass = target.hdr && (ambientOcclusion.active || contactShadows.active) &&
                         PrepareDepthPrepass(impl);
    SceneTarget opaqueTarget = target;
    opaqueTarget.depthPrepassed = prepass;

    const auto load = [](bool clear) {
        return clear ? Gfx::GraphicsLoadOp::Clear : Gfx::GraphicsLoadOp::Load;
    };
    const auto beginPass = [=](RG::RGPassContext& context,
                               bool clearColor,
                               bool clearDepth,
                               bool withColor = true,
                               bool withSceneTargets = false) {
        Gfx::GraphicsRenderPassDesc pass{};
        if (withColor)
        {
            pass.colorCount = 1u;
            pass.colors[0].target = context.Texture(color);
            pass.colors[0].load = load(clearColor);
            pass.colors[0].clearColor = {0.0f, 0.0f, 0.0f, 0.0f};
        }
        // Cleared, so what no opaque draw covers reflects nothing and moves
        // only with the camera.
        const auto clearInto = [&](RG::RGResourceId input) {
            auto& attachment = pass.colors[pass.colorCount++];
            attachment.target = context.Texture(input);
            attachment.load = Gfx::GraphicsLoadOp::Clear;
            attachment.clearColor = {0.0f, 0.0f, 0.0f, 0.0f};
        };
        if (withSceneTargets && target.reflectionInputs)
        {
            for (const auto input : reflectionInputs)
                clearInto(input);
        }
        if (withSceneTargets && motionVectors)
            clearInto(velocity);
        if (hasDepth)
        {
            pass.depth.target = context.Texture(depth);
            pass.depth.load = load(clearDepth);
            pass.depth.clearDepth = 1.0f;
        }
        Gfx::GraphicsViewport viewport{};
        viewport.width = static_cast<float>(extent.width);
        viewport.height = static_cast<float>(extent.height);
        auto& commands = context.Commands();
        return commands.BeginRenderPass(pass) && commands.SetViewport(viewport);
    };

    std::vector<RG::RGResourceUsage> written{{color, RG::RGAccess::Write}};
    std::vector<RG::RGResourceUsage> drawnOver{{color, RG::RGAccess::ReadWrite}};
    if (target.hdr)
    {
        written.push_back({depth, RG::RGAccess::Write});
        drawnOver.push_back({depth, RG::RGAccess::Read});
    }

    std::vector<RG::RGResourceUsage> opaqueInputs;
    // The fog's grid needs only the shadow map, and every draw after it
    // reads it.
    if (prepasses.volumetricFog.active)
    {
        const auto fog = AddVolumetricFogPass(impl, prepasses.volumetricFog, frame);
        opaqueInputs.push_back({fog, RG::RGAccess::Read});
        drawnOver.push_back({fog, RG::RGAccess::Read});
    }
    if (prepass)
    {
        graph.AddPass(
            "DepthPrepass", {}, {{depth, RG::RGAccess::Write}}, [&](RG::RGPassContext& context) {
                SAGA_PROFILE_BLOCK("Render::DepthPrepass");
                if (!beginPass(context, false, true, false))
                    return;
                RecordDepthPrepass(impl, context.Commands(), list.opaque, target, frame);
                (void)context.Commands().EndRenderPass();
            });
        written = {{color, RG::RGAccess::Write}};
        opaqueInputs.push_back({depth, RG::RGAccess::Read});
        if (ambientOcclusion.active)
        {
            AddAmbientOcclusionPass(impl, ambientOcclusion, depth, camera.projection);
            opaqueInputs.push_back(
                {graph.ImportTexture("GtaoVisibility", impl.ambientOcclusion.visibility),
                 RG::RGAccess::Read});
        }
        if (contactShadows.active)
        {
            AddContactShadowPass(impl, contactShadows, depth, camera);
            opaqueInputs.push_back(
                {graph.ImportTexture("ContactShadowVisibility", impl.contactShadows.visibility),
                 RG::RGAccess::Read});
        }
    }
    if (target.reflectionInputs)
    {
        for (const auto input : reflectionInputs)
            written.push_back({input, RG::RGAccess::Write});
    }
    if (motionVectors)
        written.push_back({velocity, RG::RGAccess::Write});
    opaqueTarget.motionVectors = motionVectors;

    graph.AddPass("Opaque", opaqueInputs, written, [&](RG::RGPassContext& context) {
        SAGA_PROFILE_BLOCK("Render::OpaquePass");
        if (!beginPass(context, target.hdr, target.hdr && !prepass, true, true))
            return;
        RecordSceneDraws(impl, context.Commands(), list.opaque, opaqueTarget, frame, shadowActive);
        if (context.Commands().EndRenderPass())
        {
            impl.currentFrameDiagnostics.reflectionInputsWritten += target.reflectionInputs ? 1u
                                                                                            : 0u;
            impl.currentFrameDiagnostics.motionVectorsWritten += motionVectors ? 1u : 0u;
        }
    });
    if (drawSky)
    {
        graph.AddPass("Sky", drawnOver, {}, [&](RG::RGPassContext& context) {
            SAGA_PROFILE_BLOCK("Render::SkyPass");
            if (!beginPass(context, false, false))
                return;
            RecordSky(impl, context.Commands(), target, frame);
            (void)context.Commands().EndRenderPass();
        });
    }
    // Reflections of what is on screen replace those of the sky and the
    // probe, before transparent draws cover them.
    if (target.reflectionInputs)
    {
        (void)AddScreenSpaceReflectionPass(
            impl,
            camera,
            {color, depth, reflectionInputs[0], reflectionInputs[1], reflectionInputs[2]});
    }
    graph.AddPass("Transparent", drawnOver, {}, [&](RG::RGPassContext& context) {
        SAGA_PROFILE_BLOCK("Render::TransparentPass");
        if (!beginPass(context, false, false))
            return;
        RecordSceneDraws(impl, context.Commands(), list.transparent, target, frame, shadowActive);
        RecordParticleDraws(impl, context.Commands(), target, frame);
        (void)context.Commands().EndRenderPass();
    });
    // The finished scene is blended into the history before it is tone
    // mapped.
    if (motionVectors && prepasses.temporalAA.resolve)
        AddTemporalAAPasses(impl, prepasses.temporalAA, color, depth, velocity);

    bool submitted = false;
    if (graph.Compile())
    {
        RG::RGFrameExecutionDesc desc{};
        desc.frameAlreadyOpen = true;
        submitted = impl.graphExecutor.Execute(graph, *impl.graphics, desc).submitted;
    }
    // The passes read this function's locals; nothing may run them later.
    graph.Clear();
    if (!submitted)
        LOG_CAT_ERROR(Render, "Submit: scene graph was not submitted");
    return submitted;
}

SceneTarget BackBufferSceneTarget(const Impl& impl)
{
    const auto& scDesc = impl.runtime->SwapChain()->GetDesc();
    return {FromNativeTextureFormat(scDesc.ColorBufferFormat),
            FromNativeTextureFormat(scDesc.DepthBufferFormat),
            false,
            false,
            false};
}

} // namespace SagaEngine::Render::Backend
