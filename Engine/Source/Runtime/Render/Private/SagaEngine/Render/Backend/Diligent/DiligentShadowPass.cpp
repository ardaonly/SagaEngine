// SPDX-License-Identifier: MPL-2.0
/// @file DiligentShadowPass.cpp
/// @brief The directional shadow pass as a render graph pass on the graphics
///        adapter: every shadow caster drawn into the layers of the cascaded
///        shadow map it reaches, before the scene passes sample it.

#include "SagaEngine/Core/Profiling/ProfilerMacros.h"
#include "SagaEngine/Render/Backend/Diligent/DiligentScenePasses.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <memory>
#include <string>
#include <tuple>

#include "DiligentShadowShaders.inl"

namespace SagaEngine::Render::Backend
{

namespace
{

using Impl = DiligentBackendState;

// Binding slots. The shaders read them by their graphics names: the
// constants as SagaConstants0 to 2, the albedo as SagaTexture3 with its
// sampler SagaTexture3_sampler.
constexpr std::uint32_t kLightSlot = 0u;
constexpr std::uint32_t kCasterSlot = 1u;
constexpr std::uint32_t kBonesSlot = 2u;
constexpr std::uint32_t kAlbedoSlot = 3u;
constexpr std::uint32_t kAlbedoSamplerSlot = 4u;

/// Steep receivers need more depth bias than flat ones; the constant part is
/// applied where the map is sampled, converted from texels.
constexpr float kSlopeScaledDepthBias = 1.5f;

/// Mirrors cbuffer SagaConstants0.
struct LightConstants
{
    GpuFloat4x4 lightViewProj{};
};

/// Mirrors cbuffer SagaConstants1.
struct CasterConstants
{
    GpuFloat4x4 model{};
    GpuFloat4 alpha{}; ///< x base colour alpha, y alpha cutoff
};

/// Mirrors cbuffer SagaConstants2 of the skinned vertex shader.
using BoneConstants = GpuBoneConstants;

/// The most casters one instanced draw takes.
constexpr std::uint32_t kInstancesPerDraw = 96u;

/// Mirrors cbuffer SagaConstants1 of the instanced shaders: each caster's
/// constants, read by its instance.
struct CasterInstances
{
    CasterConstants casters[kInstancesPerDraw]{};
};

static_assert(sizeof(CasterConstants) == 80u);
static_assert(sizeof(BoneConstants) <= Gfx::kMaxGraphicsInlineConstantBytes);
static_assert(sizeof(CasterInstances) <= Gfx::kMaxGraphicsInlineConstantBytes);

/// 0 to 3: static or skinned, each opaque or alpha tested. 4 and 5: static
/// drawn many at once, opaque or alpha tested.
[[nodiscard]] constexpr std::size_t VariantIndex(bool skinned, bool alphaTest) noexcept
{
    return (skinned ? 2u : 0u) + (alphaTest ? 1u : 0u);
}

[[nodiscard]] constexpr std::size_t InstancedVariant(bool alphaTest) noexcept
{
    return 4u + (alphaTest ? 1u : 0u);
}

[[nodiscard]] constexpr bool IsSkinnedVariant(std::size_t variant) noexcept
{
    return variant == 2u || variant == 3u;
}

[[nodiscard]] constexpr bool IsInstancedVariant(std::size_t variant) noexcept
{
    return variant >= 4u;
}

[[nodiscard]] constexpr bool IsAlphaVariant(std::size_t variant) noexcept
{
    return (variant & 1u) != 0u;
}

void Store(GpuFloat4x4& dst, const ::SagaEngine::Math::Mat4& src) noexcept
{
    std::memcpy(dst.m, src.Data(), sizeof(dst.m));
}

[[nodiscard]] Gfx::GraphicsBindingLayoutSlot ConstantsSlot(std::uint32_t slot,
                                                           Gfx::GraphicsBindingStableId stableId,
                                                           Gfx::GraphicsShaderStageFlags stages,
                                                           Gfx::GraphicsBindingFrequency frequency,
                                                           std::uint32_t bytes)
{
    Gfx::GraphicsBindingLayoutSlot constants{};
    constants.slot = slot;
    constants.stableId = stableId;
    constants.type = Gfx::GraphicsBindingType::InlineConstants;
    constants.stages = stages;
    constants.frequency = frequency;
    constants.constantBytes = bytes;
    return constants;
}

/// A layout names only what its shaders read: the bone palette for skinned
/// casters, the albedo for alpha tested ones.
[[nodiscard]] Gfx::GraphicsBindingLayoutDesc MakeLayout(std::size_t variant)
{
    const bool alphaTest = IsAlphaVariant(variant);
    Gfx::GraphicsBindingLayoutDesc layout{};
    layout.debugName = "ShadowLayout" + std::to_string(variant);
    layout.slots.push_back(ConstantsSlot(kLightSlot,
                                         1u,
                                         Gfx::kGraphicsShaderStageVertex,
                                         Gfx::GraphicsBindingFrequency::Pass,
                                         sizeof(LightConstants)));
    // The instanced shaders read the casters in the vertex shader only, and
    // hand the alpha on to the pixel shader.
    const bool instanced = IsInstancedVariant(variant);
    layout.slots.push_back(
        ConstantsSlot(kCasterSlot,
                      2u,
                      alphaTest && !instanced
                          ? Gfx::kGraphicsShaderStageVertex | Gfx::kGraphicsShaderStageFragment
                          : Gfx::kGraphicsShaderStageVertex,
                      Gfx::GraphicsBindingFrequency::Draw,
                      instanced ? sizeof(CasterInstances) : sizeof(CasterConstants)));
    if (IsSkinnedVariant(variant))
    {
        layout.slots.push_back(ConstantsSlot(kBonesSlot,
                                             3u,
                                             Gfx::kGraphicsShaderStageVertex,
                                             Gfx::GraphicsBindingFrequency::Draw,
                                             sizeof(BoneConstants)));
    }
    if (alphaTest)
    {
        Gfx::GraphicsBindingLayoutSlot albedo{};
        albedo.slot = kAlbedoSlot;
        albedo.stableId = 4u;
        albedo.type = Gfx::GraphicsBindingType::SampledTexture;
        albedo.stages = Gfx::kGraphicsShaderStageFragment;
        albedo.frequency = Gfx::GraphicsBindingFrequency::Material;
        albedo.pairedSamplerSlot = kAlbedoSamplerSlot;
        // A material without an albedo reads the adapter's white texture.
        albedo.required = false;
        albedo.fallbackPolicy = Gfx::GraphicsBindingFallbackPolicy::OptionalSampledTexture;
        layout.slots.push_back(albedo);

        Gfx::GraphicsBindingLayoutSlot sampler{};
        sampler.slot = kAlbedoSamplerSlot;
        sampler.stableId = 5u;
        sampler.type = Gfx::GraphicsBindingType::Sampler;
        sampler.stages = Gfx::kGraphicsShaderStageFragment;
        sampler.frequency = Gfx::GraphicsBindingFrequency::Material;
        layout.slots.push_back(sampler);
    }
    return layout;
}

[[nodiscard]] Gfx::BindingSetHandle MakeBindingSet(Impl& impl,
                                                   std::size_t variant,
                                                   Gfx::TextureHandle albedo)
{
    auto& pass = impl.shadowPass;
    Gfx::GraphicsBindingSetDesc desc{};
    desc.debugName = "ShadowInputs" + std::to_string(variant);
    desc.layout = pass.layouts[variant];
    if (IsAlphaVariant(variant))
    {
        if (albedo.IsValid())
        {
            Gfx::GraphicsBindingResourceRef texture{};
            texture.slot = kAlbedoSlot;
            texture.stableId = 4u;
            texture.kind = Gfx::GraphicsResourceKind::Texture;
            texture.handle = albedo;
            desc.resources.push_back(texture);
        }
        Gfx::GraphicsBindingResourceRef sampler{};
        sampler.slot = kAlbedoSamplerSlot;
        sampler.stableId = 5u;
        sampler.kind = Gfx::GraphicsResourceKind::Sampler;
        sampler.handle = pass.albedoSampler;
        desc.resources.push_back(sampler);
    }
    return impl.graphics->CreateBindingSet(desc);
}

[[nodiscard]] Gfx::ShaderHandle CompileShader(Gfx::IGraphicsBackend& gfx,
                                              const char* name,
                                              const char* identity,
                                              Gfx::ShaderStage stage,
                                              const char* defines,
                                              const char* body)
{
    Gfx::ShaderDesc desc{};
    desc.debugName = name;
    desc.sourceIdentity = identity;
    desc.stage = stage;
    desc.source = defines;
    desc.source += ShadowShaders::kShadowCommonHLSL;
    desc.source += body;
    return gfx.CreateShader(desc);
}

/// Makes the shaders, sampler, layouts and plain binding sets once.
[[nodiscard]] bool EnsureShared(Impl& impl)
{
    auto& pass = impl.shadowPass;
    if (pass.ready)
        return true;
    if (pass.failed)
        return false;

    auto& gfx = *impl.graphics;
    const std::string instanced = "#define SAGA_INSTANCED 1\n#define SAGA_INSTANCES " +
                                  std::to_string(kInstancesPerDraw) + "\n";
    pass.staticVS = CompileShader(gfx,
                                  "Shadow VS",
                                  "SagaEngine/Render/Shadow.vs",
                                  Gfx::ShaderStage::Vertex,
                                  "",
                                  ShadowShaders::kShadowVSBody);
    pass.skinnedVS = CompileShader(gfx,
                                   "Shadow Skinned VS",
                                   "SagaEngine/Render/ShadowSkinned.vs",
                                   Gfx::ShaderStage::Vertex,
                                   "#define SAGA_SKINNED 1\n",
                                   ShadowShaders::kShadowVSBody);
    pass.alphaPS = CompileShader(gfx,
                                 "Shadow Alpha PS",
                                 "SagaEngine/Render/ShadowAlpha.ps",
                                 Gfx::ShaderStage::Fragment,
                                 "",
                                 ShadowShaders::kShadowAlphaPSBody);
    pass.instancedVS = CompileShader(gfx,
                                     "Shadow Instanced VS",
                                     "SagaEngine/Render/ShadowInstanced.vs",
                                     Gfx::ShaderStage::Vertex,
                                     instanced.c_str(),
                                     ShadowShaders::kShadowVSBody);
    pass.instancedAlphaPS = CompileShader(gfx,
                                          "Shadow Instanced Alpha PS",
                                          "SagaEngine/Render/ShadowInstancedAlpha.ps",
                                          Gfx::ShaderStage::Fragment,
                                          instanced.c_str(),
                                          ShadowShaders::kShadowAlphaPSBody);

    // The scene pass samples the albedo the same way.
    Gfx::SamplerDesc sampler{};
    sampler.debugName = "ShadowAlbedoSampler";
    sampler.addressU = Gfx::AddressMode::Repeat;
    sampler.addressV = Gfx::AddressMode::Repeat;
    sampler.addressW = Gfx::AddressMode::Repeat;
    sampler.maxAnisotropy = 8u;
    pass.albedoSampler = gfx.CreateSampler(sampler);

    bool ok = pass.staticVS.IsValid() && pass.skinnedVS.IsValid() && pass.alphaPS.IsValid() &&
              pass.instancedVS.IsValid() && pass.instancedAlphaPS.IsValid() &&
              pass.albedoSampler.IsValid();
    for (std::size_t variant = 0; ok && variant < kShadowVariantCount; ++variant)
    {
        pass.layouts[variant] = gfx.CreateBindingLayout(MakeLayout(variant));
        ok = pass.layouts[variant].IsValid();
        if (ok)
        {
            pass.plainSets[variant] = MakeBindingSet(impl, variant, {});
            ok = pass.plainSets[variant].IsValid();
        }
    }
    if (!ok)
    {
        LOG_CAT_ERROR(Render, "Shadow pass: failed to create shaders, sampler or layouts");
        DestroyShadowPassResources(impl);
        pass.failed = true;
        return false;
    }
    pass.ready = true;
    return true;
}

[[nodiscard]] Gfx::PipelineHandle FindOrCreatePipeline(Impl& impl,
                                                       std::size_t variant,
                                                       Gfx::CullMode cullMode)
{
    auto& pass = impl.shadowPass;
    for (const auto& entry : pass.pipelines)
    {
        if (entry.variant == variant && entry.cullMode == cullMode)
            return entry.handle;
    }

    Gfx::PipelineDesc desc{};
    desc.debugName = "ShadowPipeline" + std::to_string(variant);
    const bool instanced = IsInstancedVariant(variant);
    desc.vertexShader = instanced                   ? pass.instancedVS
                        : IsSkinnedVariant(variant) ? pass.skinnedVS
                                                    : pass.staticVS;
    desc.fragmentShader = !IsAlphaVariant(variant) ? Gfx::ShaderHandle{}
                          : instanced              ? pass.instancedAlphaPS
                                                   : pass.alphaPS;
    // What the shadow shaders read of the 76-byte mesh vertex. The bone
    // attributes end the vertex, so the stride comes out whole.
    desc.vertexLayout = {
        {0u, 0u, 0u, Gfx::VertexElementFormat::Float32x3},  // position
        {4u, 0u, 40u, Gfx::VertexElementFormat::Float32x2}, // first UV
        {6u, 0u, 56u, Gfx::VertexElementFormat::Uint8x4},   // bone indices
        {7u, 0u, 60u, Gfx::VertexElementFormat::Float32x4}, // bone weights
    };
    desc.colorTargetCount = 0u;
    desc.colorFormat = Gfx::ResourceFormat::Unknown;
    desc.depthFormat = Gfx::ResourceFormat::Depth32Float;
    desc.depthTest = true;
    desc.depthWrite = true;
    desc.cullMode = cullMode;
    desc.frontCounterClockwise = true;
    desc.slopeScaledDepthBias = kSlopeScaledDepthBias;
    desc.bindingLayout = pass.layouts[variant];
    const auto pipeline = impl.graphics->CreatePipeline(desc);
    // A failed variant is remembered too, so it is not retried each frame.
    pass.pipelines.push_back({variant, cullMode, pipeline});
    if (!pipeline.IsValid())
        LOG_CAT_ERROR(Render, ("Shadow pass: failed to create " + desc.debugName).c_str());
    return pipeline;
}

/// Binding set that reads `albedo`, or the white fallback when it is invalid.
[[nodiscard]] Gfx::BindingSetHandle BindingSetFor(Impl& impl,
                                                  std::size_t variant,
                                                  Gfx::TextureHandle albedo)
{
    auto& pass = impl.shadowPass;
    if (!IsAlphaVariant(variant) || !albedo.IsValid())
        return pass.plainSets[variant];
    for (const auto& entry : pass.albedoSets)
    {
        if (entry.variant == variant && entry.albedo.index == albedo.index &&
            entry.albedo.generation == albedo.generation)
            return entry.set;
    }
    const auto set = MakeBindingSet(impl, variant, albedo);
    if (set.IsValid())
        pass.albedoSets.push_back({variant, albedo, set});
    return set;
}

/// The adapter texture behind a material's albedo, invalid when it has none.
[[nodiscard]] Gfx::TextureHandle AlbedoOf(const Impl& impl, const MaterialGPU& material) noexcept
{
    if (material.albedoTex == TextureHandle::kInvalid)
        return {};
    const auto it = impl.textureCache.find(material.albedoTex);
    return it != impl.textureCache.end() ? it->second.texture : Gfx::TextureHandle{};
}

/// One caster, ready to record. A static caster also has the pipeline
/// and set that draw it with others of its mesh at once.
struct ShadowDraw
{
    const DrawRecord* record = nullptr;
    Gfx::PipelineHandle pipeline{};
    Gfx::BindingSetHandle bindingSet{};
    Gfx::PipelineHandle instancedPipeline{};
    Gfx::BindingSetHandle instancedSet{};
    CasterConstants constants{};
    std::uint64_t viewMask = 0u; ///< Bit i: the caster reaches view i.
};

[[nodiscard]] bool Same(const Gfx::GraphicsHandle& a, const Gfx::GraphicsHandle& b) noexcept
{
    return a.index == b.index && a.generation == b.generation;
}

/// Casters that one instanced draw can take together: the same level of
/// the same mesh through the same pipeline and set.
[[nodiscard]] bool SameBatch(const ShadowDraw& a, const ShadowDraw& b) noexcept
{
    return a.instancedPipeline.IsValid() && b.instancedPipeline.IsValid() &&
           Same(a.instancedPipeline, b.instancedPipeline) && Same(a.instancedSet, b.instancedSet) &&
           &a.record->Geometry() == &b.record->Geometry();
}

/// Orders casters so that each batch is in one run. The shadow map keeps
/// the nearest depth whatever order it is drawn in, so the map stays the
/// same.
[[nodiscard]] bool BatchBefore(const ShadowDraw& a, const ShadowDraw& b) noexcept
{
    const auto key = [](const ShadowDraw& draw) {
        const auto& mesh = draw.record->Geometry();
        return std::tuple(!draw.instancedPipeline.IsValid(),
                          draw.instancedPipeline.index,
                          draw.instancedPipeline.generation,
                          draw.instancedSet.index,
                          draw.instancedSet.generation,
                          reinterpret_cast<std::uintptr_t>(&mesh));
    };
    return key(a) < key(b);
}

/// The views a caster is drawn into. Skinned casters move away from their
/// bind pose bounds, so they go into every view.
[[nodiscard]] std::uint64_t ViewMaskOf(const DrawRecord& record,
                                       const std::vector<ShadowView>& views,
                                       bool cullDepth) noexcept
{
    const std::uint64_t all = views.size() >= 64u ? ~std::uint64_t{0}
                                                  : (std::uint64_t{1} << views.size()) - 1u;
    if (record.skinned || !record.mesh->hasBounds)
        return all;
    std::uint64_t mask = 0u;
    for (std::size_t view = 0; view < views.size(); ++view)
    {
        if (BoundsTouchView(
                record.mesh->bounds, record.item->model, views[view].viewProj, cullDepth))
            mask |= std::uint64_t{1} << view;
    }
    return mask;
}

/// What layer `view` of `views` is drawn from: the view and, in order,
/// every caster that reaches it with its pipeline, set, geometry, constants
/// and bones. Two equal signatures draw the same layer.
[[nodiscard]] std::vector<std::uint32_t> LayerSignature(const ShadowView& view,
                                                        std::size_t index,
                                                        const std::vector<ShadowDraw>& draws)
{
    std::vector<std::uint32_t> words;
    const auto add = [&words](const void* data, std::size_t bytes) {
        const std::size_t at = words.size();
        words.resize(at + bytes / sizeof(std::uint32_t));
        std::memcpy(words.data() + at, data, bytes);
    };
    add(view.viewProj.Data(), 16u * sizeof(float));
    add(&view.scale, sizeof(view.scale));
    const std::uint64_t bit = std::uint64_t{1} << index;
    for (const auto& draw : draws)
    {
        if ((draw.viewMask & bit) == 0u)
            continue;
        const auto& mesh = draw.record->Geometry();
        const std::uint32_t handles[] = {draw.pipeline.index,
                                         draw.pipeline.generation,
                                         draw.bindingSet.index,
                                         draw.bindingSet.generation,
                                         mesh.vertexBuffer.index,
                                         mesh.vertexBuffer.generation,
                                         mesh.indexBuffer.index,
                                         mesh.indexBuffer.generation,
                                         mesh.indexCount,
                                         mesh.vertexCount};
        add(handles, sizeof(handles));
        add(&draw.constants, sizeof(draw.constants));
        if (draw.record->skinned)
        {
            const auto& item = *draw.record->item;
            const std::uint32_t boneCount = std::min<std::uint32_t>(item.boneCount, kSceneMaxBones);
            add(&boneCount, sizeof(boneCount));
            add(item.boneMatrices, boneCount * sizeof(GpuFloat4x4));
        }
    }
    return words;
}

static_assert(sizeof(CasterConstants) % sizeof(std::uint32_t) == 0u);

} // namespace

bool DrawShadowViews(Impl& impl,
                     const DrawList& list,
                     Gfx::TextureHandle mapTexture,
                     std::uint32_t size,
                     const std::vector<ShadowView>& views,
                     bool cullDepth,
                     const char* passName,
                     std::uint32_t& drawCalls,
                     ShadowLayerCache* cache,
                     std::uint32_t* reused)
{
    if (!impl.graphics || !mapTexture.IsValid() || views.empty() || views.size() > 64u ||
        !EnsureShared(impl))
    {
        if (cache)
            *cache = {};
        return false;
    }

    const bool instancing = impl.quality.applied.geometry.instancing;
    std::vector<ShadowDraw> draws;
    draws.reserve(list.opaque.size());
    for (const auto& record : list.opaque)
    {
        const MaterialGPU& mat = *record.material;
        if (!mat.castsShadows)
            continue;
        const auto viewMask = ViewMaskOf(record, views, cullDepth);
        if (viewMask == 0u)
            continue;
        const bool alphaTest = mat.renderQueue == MaterialRenderQueue::AlphaTest;
        const auto variant = VariantIndex(record.skinned, alphaTest);
        // Front culling is not kept: a front-culled caster would leave the
        // map without its lit side.
        const auto cullMode = mat.cullMode == MaterialCullMode::None ? Gfx::CullMode::None
                                                                     : Gfx::CullMode::Back;
        const auto pipeline = FindOrCreatePipeline(impl, variant, cullMode);
        const auto bindingSet = BindingSetFor(
            impl, variant, alphaTest ? AlbedoOf(impl, mat) : Gfx::TextureHandle{});
        if (!pipeline.IsValid() || !bindingSet.IsValid())
            continue;

        ShadowDraw draw{};
        draw.record = &record;
        draw.pipeline = pipeline;
        draw.bindingSet = bindingSet;
        draw.viewMask = viewMask;
        Store(draw.constants.model, record.item->model);
        draw.constants.alpha = {
            mat.baseColor.w * record.item->tint[3], mat.alphaCutoff, 0.0f, 0.0f};
        if (instancing && !record.skinned)
        {
            const auto instancedVariant = InstancedVariant(alphaTest);
            draw.instancedPipeline = FindOrCreatePipeline(impl, instancedVariant, cullMode);
            draw.instancedSet = BindingSetFor(
                impl, instancedVariant, alphaTest ? AlbedoOf(impl, mat) : Gfx::TextureHandle{});
            if (!draw.instancedSet.IsValid())
                draw.instancedPipeline = {};
        }
        draws.push_back(draw);
    }
    if (instancing)
        std::stable_sort(draws.begin(), draws.end(), BatchBefore);

    // The views whose layer must be drawn: all of them, or with a cache, the
    // ones not last drawn just the same into this map.
    std::vector<std::size_t> drawn;
    std::vector<std::vector<std::uint32_t>> signatures(views.size());
    if (cache &&
        !(cache->map.index == mapTexture.index && cache->map.generation == mapTexture.generation))
        *cache = {mapTexture, {}};
    for (std::size_t view = 0; view < views.size(); ++view)
    {
        if (cache)
        {
            signatures[view] = LayerSignature(views[view], view, draws);
            const auto layer = views[view].layer;
            if (layer < cache->layers.size() && cache->layers[layer] == signatures[view])
            {
                if (reused)
                    ++*reused;
                continue;
            }
        }
        drawn.push_back(view);
    }
    if (drawn.empty())
        return true;

    auto& graph = impl.frameGraph;
    graph.Clear();
    const auto map = graph.ImportTexture(std::string(passName) + "Map", mapTexture);
    bool recorded = false;
    graph.AddPass(passName, {}, {{map, RG::RGAccess::Write}}, [&](RG::RGPassContext& context) {

        auto& commands = context.Commands();
        auto bones = std::make_unique<BoneConstants>();
        auto instances = std::make_unique<CasterInstances>();
        auto& diag = impl.currentFrameDiagnostics;
        for (const std::size_t view : drawn)
        {
            Gfx::GraphicsRenderPassDesc pass{};
            pass.depth.target = context.Texture(map);
            pass.depth.arrayLayer = static_cast<std::uint16_t>(views[view].layer);
            pass.depth.load = Gfx::GraphicsLoadOp::Clear;
            pass.depth.clearDepth = 1.0f;
            // A view drawn smaller takes the top left of its layer; the rest
            // stays clear.
            Gfx::GraphicsViewport viewport{};
            viewport.width = static_cast<float>(size) * views[view].scale;
            viewport.height = viewport.width;
            if (!commands.BeginRenderPass(pass) || !commands.SetViewport(viewport))
                return;

            LightConstants light{};
            Store(light.lightViewProj, views[view].viewProj);
            const std::uint64_t bit = std::uint64_t{1} << view;

            // Each render pass binds its pipelines and constants afresh.
            Gfx::PipelineHandle lastPipeline{};
            Gfx::BindingSetHandle lastSet{};
            bool ok = true;
            for (std::size_t first = 0; ok && first < draws.size(); ++first)
            {
                const auto& draw = draws[first];
                if ((draw.viewMask & bit) == 0u)
                    continue;
                // The casters of this batch that reach the view, in one draw
                // when there are two or more.
                std::uint32_t count = 0u;
                std::size_t next = first;
                if (draw.instancedPipeline.IsValid())
                {
                    for (; next < draws.size() && count < kInstancesPerDraw &&
                           SameBatch(draw, draws[next]);
                         ++next)
                    {
                        if ((draws[next].viewMask & bit) != 0u)
                            instances->casters[count++] = draws[next].constants;
                    }
                }
                const bool batched = count >= 2u;
                const auto pipeline = batched ? draw.instancedPipeline : draw.pipeline;
                const auto bindingSet = batched ? draw.instancedSet : draw.bindingSet;
                if (batched)
                    first = next - 1u;
                else
                    count = 1u;

                const auto& record = *draw.record;
                const auto& mesh = record.Geometry();
                const bool newPipeline = !Same(pipeline, lastPipeline);
                const bool newSet = newPipeline || !Same(bindingSet, lastSet);
                if (newPipeline)
                    ok = commands.SetPipeline(pipeline);
                // A new binding set starts its constants afresh.
                if (ok && newSet)
                    ok = commands.SetBindingSet(bindingSet) &&
                         commands.SetConstants(kLightSlot, light);
                ok = ok && (batched ? commands.SetConstants(kCasterSlot, *instances)
                                    : commands.SetConstants(kCasterSlot, draw.constants));
                if (ok && record.skinned)
                {
                    const auto& item = *record.item;
                    const std::uint32_t boneCount = std::min<std::uint32_t>(item.boneCount,
                                                                            kSceneMaxBones);
                    std::memcpy(bones->bones, item.boneMatrices, boneCount * sizeof(GpuFloat4x4));
                    std::memset(&bones->bones[boneCount],
                                0,
                                (kSceneMaxBones - boneCount) * sizeof(GpuFloat4x4));
                    ok = commands.SetConstants(kBonesSlot, *bones);
                }
                if (!ok)
                    break;
                lastPipeline = pipeline;
                lastSet = bindingSet;

                const bool indexed = mesh.indexBuffer.IsValid() && mesh.indexCount > 0;
                ok = commands.SetVertexBuffer(mesh.vertexBuffer) &&
                     (indexed ? commands.SetIndexBuffer(mesh.indexBuffer) &&
                                    commands.DrawIndexed({mesh.indexCount, count, 0u, 0, 0u})
                              : commands.Draw({mesh.vertexCount, count, 0u, 0u}));
                if (!ok)
                    break;
                ++drawCalls;
                if (batched)
                {
                    ++diag.instancedDrawCalls;
                    diag.instancedDrawItems += count;
                }
            }
            (void)commands.EndRenderPass();
            if (!ok)
                return;
        }
        recorded = true;
    });

    bool submitted = false;
    if (graph.Compile())
    {
        RG::RGFrameExecutionDesc desc{};
        desc.frameAlreadyOpen = true;
        submitted = impl.graphExecutor.Execute(graph, *impl.graphics, desc).submitted;
    }
    // The pass reads this function's locals; nothing may run it later.
    graph.Clear();
    if (!cache)
        return submitted && recorded;
    if (!submitted || !recorded)
    {
        *cache = {};
        return false;
    }
    for (const std::size_t view : drawn)
    {
        const auto layer = views[view].layer;
        if (cache->layers.size() <= layer)
            cache->layers.resize(layer + 1u);
        cache->layers[layer] = std::move(signatures[view]);
    }
    return true;
}

bool RenderShadowGraph(Impl& impl, const DrawList& list, const ShadowCascades& cascades)
{
    SAGA_PROFILE_BLOCK("Render::ShadowPass");
    if (!impl.shadow.texture.IsValid() || cascades.count == 0u ||
        cascades.count > impl.shadow.cascades)
        return false;

    std::vector<ShadowView> views(cascades.count);
    for (std::uint32_t cascade = 0; cascade < cascades.count; ++cascade)
        views[cascade] = {cascades.viewProj[cascade], cascade};
    auto& diag = impl.currentFrameDiagnostics;
    if (!DrawShadowViews(impl,
                         list,
                         impl.shadow.texture,
                         impl.shadow.width,
                         views,
                         false,
                         "Shadow",
                         diag.shadowPassDrawCalls))
    {
        LOG_CAT_ERROR(Render, "Submit: shadow graph was not submitted");
        return false;
    }
    ++diag.shadowPassExecuted;
    return true;
}

void ForgetShadowAlbedo(Impl& impl, Gfx::TextureHandle texture) noexcept
{
    auto& sets = impl.shadowPass.albedoSets;
    const auto reads = [&](const ShadowPassResources::AlbedoSet& entry) {
        return entry.albedo.index == texture.index && entry.albedo.generation == texture.generation;
    };
    if (impl.graphics)
    {
        for (const auto& entry : sets)
        {
            if (reads(entry) && entry.set.IsValid())
                impl.graphics->DestroyBindingSet(entry.set);
        }
    }
    sets.erase(std::remove_if(sets.begin(), sets.end(), reads), sets.end());
}

void DestroyShadowPassResources(Impl& impl) noexcept
{
    auto& pass = impl.shadowPass;
    if (impl.graphics)
    {
        auto& gfx = *impl.graphics;
        for (const auto& entry : pass.albedoSets)
        {
            if (entry.set.IsValid())
                gfx.DestroyBindingSet(entry.set);
        }
        for (const auto& set : pass.plainSets)
        {
            if (set.IsValid())
                gfx.DestroyBindingSet(set);
        }
        for (const auto& entry : pass.pipelines)
        {
            if (entry.handle.IsValid())
                gfx.DestroyPipeline(entry.handle);
        }
        for (const auto& layout : pass.layouts)
        {
            if (layout.IsValid())
                gfx.DestroyBindingLayout(layout);
        }
        if (pass.albedoSampler.IsValid())
            gfx.DestroySampler(pass.albedoSampler);
        for (const auto shader :
             {pass.instancedAlphaPS, pass.instancedVS, pass.alphaPS, pass.skinnedVS, pass.staticVS})
        {
            if (shader.IsValid())
                gfx.DestroyShader(shader);
        }
    }
    pass = {};
}

} // namespace SagaEngine::Render::Backend
