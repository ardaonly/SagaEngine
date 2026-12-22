// SPDX-License-Identifier: MPL-2.0
/// @file DiligentDepthPrepass.cpp
/// @brief The camera's depth drawn before the opaque draws, so that ambient
///        occlusion can read it before anything is lit. The draws use the
///        scene's own vertex shaders, so the opaque draws that follow land
///        on exactly the depth written here and test it with LessEqual.

#include "SagaEngine/Core/Profiling/ProfilerMacros.h"
#include "SagaEngine/Render/Backend/Diligent/DiligentScenePasses.h"

#include <algorithm>
#include <cstring>
#include <memory>
#include <string>

namespace SagaEngine::Render::Backend
{

namespace
{

using Impl = DiligentBackendState;

// The scene's slots: the shaders are the scene's, so they read the
// constants as SagaConstants0 to 2 and the albedo as SagaTexture3 with its
// sampler SagaTexture3_sampler.
constexpr std::uint32_t kFrameSlot = 0u;
constexpr std::uint32_t kObjectSlot = 1u;
constexpr std::uint32_t kBonesSlot = 2u;
constexpr std::uint32_t kAlbedoSlot = 3u;
constexpr std::uint32_t kAlbedoSamplerSlot = 4u;
// A batch's instances, read by the scene's instanced vertex shader as
// SagaConstants40.
constexpr std::uint32_t kInstancesSlot = 40u;

/// Alpha-tested draws only: drops the texels the scene's pixel shader drops,
/// with the same albedo, sampler and cutoff.
constexpr char kAlphaPSBody[] = R"(
Texture2D    SagaTexture3;
SamplerState SagaTexture3_sampler;

void main(in ScenePSInput PSIn)
{
    float4 texColor = SagaTexture3.Sample(SagaTexture3_sampler, PSIn.UV) * g_BaseColor;
    clip(texColor.a - g_Material.w);
}
)";

/// 0 to 3: static or skinned, each opaque or alpha tested. 4 and 5: a
/// batch of static draws, opaque or alpha tested.
[[nodiscard]] constexpr std::size_t VariantIndex(bool skinned,
                                                 bool alphaTest,
                                                 bool instanced) noexcept
{
    return (instanced ? 4u : skinned ? 2u : 0u) + (alphaTest ? 1u : 0u);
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

[[nodiscard]] bool Same(const Gfx::GraphicsHandle& a, const Gfx::GraphicsHandle& b) noexcept
{
    return a.index == b.index && a.generation == b.generation;
}

void AddConstants(Gfx::GraphicsBindingLayoutDesc& layout,
                  std::uint32_t slot,
                  Gfx::GraphicsShaderStageFlags stages,
                  Gfx::GraphicsBindingFrequency frequency,
                  std::uint32_t bytes)
{
    Gfx::GraphicsBindingLayoutSlot constants{};
    constants.slot = slot;
    constants.stableId = slot + 1u;
    constants.type = Gfx::GraphicsBindingType::InlineConstants;
    constants.stages = stages;
    constants.frequency = frequency;
    constants.constantBytes = bytes;
    layout.slots.push_back(constants);
}

/// The frame and object constants the scene's vertex shader reads, the bones
/// for skinned draws, and the albedo for alpha-tested ones. A batch's vertex
/// shader reads its instances in place of the object constants, which only
/// an alpha-tested batch's pixel shader still reads.
[[nodiscard]] Gfx::GraphicsBindingLayoutDesc MakeLayout(std::size_t variant)
{
    const bool alphaTest = IsAlphaVariant(variant);
    const bool instanced = IsInstancedVariant(variant);
    Gfx::GraphicsBindingLayoutDesc layout{};
    layout.debugName = "DepthPrepassLayout" + std::to_string(variant);
    AddConstants(layout,
                 kFrameSlot,
                 Gfx::kGraphicsShaderStageVertex,
                 Gfx::GraphicsBindingFrequency::Pass,
                 sizeof(GpuFrameConstants));
    if (!instanced || alphaTest)
        AddConstants(layout,
                     kObjectSlot,
                     instanced ? Gfx::kGraphicsShaderStageFragment
                     : alphaTest
                         ? Gfx::kGraphicsShaderStageVertex | Gfx::kGraphicsShaderStageFragment
                         : Gfx::kGraphicsShaderStageVertex,
                     Gfx::GraphicsBindingFrequency::Draw,
                     sizeof(GpuObjectConstants));
    if (instanced)
        AddConstants(layout,
                     kInstancesSlot,
                     Gfx::kGraphicsShaderStageVertex,
                     Gfx::GraphicsBindingFrequency::Draw,
                     sizeof(GpuInstanceBatch));
    if (IsSkinnedVariant(variant))
        AddConstants(layout,
                     kBonesSlot,
                     Gfx::kGraphicsShaderStageVertex,
                     Gfx::GraphicsBindingFrequency::Draw,
                     sizeof(GpuBoneConstants));
    if (alphaTest)
    {
        Gfx::GraphicsBindingLayoutSlot albedo{};
        albedo.slot = kAlbedoSlot;
        albedo.stableId = kAlbedoSlot + 1u;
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
        sampler.stableId = kAlbedoSamplerSlot + 1u;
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
    auto& prepass = impl.depthPrepass;
    Gfx::GraphicsBindingSetDesc desc{};
    desc.debugName = "DepthPrepassInputs" + std::to_string(variant);
    desc.layout = prepass.layouts[variant];
    if (IsAlphaVariant(variant))
    {
        if (albedo.IsValid())
        {
            Gfx::GraphicsBindingResourceRef texture{};
            texture.slot = kAlbedoSlot;
            texture.stableId = kAlbedoSlot + 1u;
            texture.kind = Gfx::GraphicsResourceKind::Texture;
            texture.handle = albedo;
            desc.resources.push_back(texture);
        }
        Gfx::GraphicsBindingResourceRef sampler{};
        sampler.slot = kAlbedoSamplerSlot;
        sampler.stableId = kAlbedoSamplerSlot + 1u;
        sampler.kind = Gfx::GraphicsResourceKind::Sampler;
        sampler.handle = impl.sceneDraws.materialSampler;
        desc.resources.push_back(sampler);
    }
    return impl.graphics->CreateBindingSet(desc);
}

/// Makes the alpha shader, the layouts and the sets without an albedo once.
[[nodiscard]] bool EnsureShared(Impl& impl)
{
    auto& prepass = impl.depthPrepass;
    if (prepass.ready)
        return true;
    if (prepass.failed)
        return false;

    auto& gfx = *impl.graphics;
    Gfx::ShaderDesc alpha{};
    alpha.debugName = "Depth Prepass Alpha PS";
    alpha.sourceIdentity = "SagaEngine/Render/DepthPrepassAlpha.ps";
    alpha.stage = Gfx::ShaderStage::Fragment;
    alpha.source = std::string(SceneCommonShaderSource()) + kAlphaPSBody;
    prepass.alphaPS = gfx.CreateShader(alpha);

    bool ok = prepass.alphaPS.IsValid();
    for (std::size_t variant = 0; ok && variant < kDepthPrepassVariantCount; ++variant)
    {
        prepass.layouts[variant] = gfx.CreateBindingLayout(MakeLayout(variant));
        ok = prepass.layouts[variant].IsValid();
        if (ok)
        {
            prepass.plainSets[variant] = MakeBindingSet(impl, variant, {});
            ok = prepass.plainSets[variant].IsValid();
        }
    }
    if (!ok)
    {
        LOG_CAT_ERROR(Render, "Depth prepass: failed to create its shader or layouts");
        DestroyDepthPrepassResources(impl);
        prepass.failed = true;
        return false;
    }
    prepass.ready = true;
    return true;
}

[[nodiscard]] Gfx::PipelineHandle FindOrCreatePipeline(Impl& impl,
                                                       std::size_t variant,
                                                       Gfx::CullMode cullMode)
{
    auto& prepass = impl.depthPrepass;
    for (const auto& entry : prepass.pipelines)
    {
        if (entry.variant == variant && entry.cullMode == cullMode)
            return entry.handle;
    }

    auto& draws = impl.sceneDraws;
    // The opaque pass draws a batch with the same shader.
    auto& instancedVS = draws.instancedVS[0];
    if (IsInstancedVariant(variant) && !instancedVS.IsValid())
        instancedVS = CreateSceneInstancedShader(impl, false);
    Gfx::PipelineDesc desc{};
    desc.debugName = "DepthPrepass" + std::to_string(variant);
    desc.vertexShader = IsInstancedVariant(variant) ? instancedVS
                        : IsSkinnedVariant(variant) ? draws.skinnedVS
                                                    : draws.staticVS;
    desc.fragmentShader = IsAlphaVariant(variant) ? prepass.alphaPS : Gfx::ShaderHandle{};
    desc.vertexLayout = SceneVertexLayout();
    desc.colorTargetCount = 0u;
    desc.colorFormat = Gfx::ResourceFormat::Unknown;
    desc.depthFormat = Gfx::ResourceFormat::Depth32Float;
    desc.depthTest = true;
    desc.depthWrite = true;
    desc.cullMode = cullMode;
    desc.frontCounterClockwise = true;
    desc.bindingLayout = prepass.layouts[variant];
    const auto pipeline = impl.graphics->CreatePipeline(desc);
    // A failed variant is remembered too, so it is not retried each frame.
    prepass.pipelines.push_back({variant, cullMode, pipeline});
    if (!pipeline.IsValid())
        LOG_CAT_ERROR(Render, ("Depth prepass: failed to create " + desc.debugName).c_str());
    return pipeline;
}

/// Binding set that reads `albedo`, or the white fallback when it is invalid.
[[nodiscard]] Gfx::BindingSetHandle BindingSetFor(Impl& impl,
                                                  std::size_t variant,
                                                  Gfx::TextureHandle albedo)
{
    auto& prepass = impl.depthPrepass;
    if (!IsAlphaVariant(variant) || !albedo.IsValid())
        return prepass.plainSets[variant];
    for (const auto& entry : prepass.albedoSets)
    {
        if (entry.variant == variant && Same(entry.albedo, albedo))
            return entry.set;
    }
    const auto set = MakeBindingSet(impl, variant, albedo);
    if (set.IsValid())
        prepass.albedoSets.push_back({variant, albedo, set});
    return set;
}

[[nodiscard]] Gfx::TextureHandle AlbedoOf(const Impl& impl, const MaterialGPU& material) noexcept
{
    if (material.albedoTex == TextureHandle::kInvalid)
        return {};
    const auto it = impl.textureCache.find(material.albedoTex);
    return it != impl.textureCache.end() ? it->second.texture : Gfx::TextureHandle{};
}

} // namespace

bool PrepareDepthPrepass(Impl& impl)
{
    return impl.graphics && EnsureShared(impl);
}

void RecordDepthPrepass(Impl& impl,
                        Gfx::GraphicsCommandList& commands,
                        const std::vector<DrawRecord>& records,
                        const SceneTarget& target,
                        const GpuFrameConstants& frame)
{
    auto& diag = impl.currentFrameDiagnostics;
    auto bones = std::make_unique<GpuBoneConstants>();
    auto batch = std::make_unique<GpuInstanceBatch>();
    const bool instancing = impl.quality.applied.geometry.instancing;
    Gfx::PipelineHandle lastPipeline{};
    Gfx::BindingSetHandle lastSet{};

    // The same batches as the opaque pass, so that each draw lands on
    // exactly the depth its opaque draw tests.
    for (std::size_t first = 0; first < records.size();)
    {
        const auto& record = records[first];
        const auto count = static_cast<std::uint32_t>(SceneBatchLength(records, first, instancing));
        first += count;
        const MaterialGPU& mat = *record.material;
        // What does not write depth in the opaque pass is not drawn here.
        if (!mat.writesDepth)
            continue;
        const bool alphaTest = mat.renderQueue == MaterialRenderQueue::AlphaTest;
        const bool instanced = count > 1u;
        const auto variant = VariantIndex(record.skinned, alphaTest, instanced);
        const auto pipeline = FindOrCreatePipeline(impl,
                                                   variant,
                                                   SceneCullMode(mat.cullMode, target.mirrored));
        const auto set = BindingSetFor(impl,
                                       variant,
                                       alphaTest ? AlbedoOf(impl, mat) : Gfx::TextureHandle{});
        if (!pipeline.IsValid() || !set.IsValid())
            continue;

        const bool newPipeline = !Same(pipeline, lastPipeline);
        const bool newSet = newPipeline || !Same(set, lastSet);
        bool ok = !newPipeline || commands.SetPipeline(pipeline);
        // A new binding set starts its constants afresh.
        if (ok && newSet)
            ok = commands.SetBindingSet(set) && commands.SetConstants(kFrameSlot, frame);
        if (instanced)
        {
            const auto* batchRecords = &records[first - count];
            for (std::uint32_t i = 0; i < count; ++i)
                batch->instances[i] = SceneInstanceConstants(batchRecords[i]);
            ok = ok && commands.SetConstants(kInstancesSlot, *batch);
        }
        if (!instanced || alphaTest)
            ok = ok && commands.SetConstants(kObjectSlot, SceneObjectConstants(record, false));
        if (ok && record.skinned)
        {
            FillSceneBones(*bones, *record.item);
            ok = commands.SetConstants(kBonesSlot, *bones);
        }
        if (!ok)
            break;
        lastPipeline = pipeline;
        lastSet = set;

        const auto& mesh = record.Geometry();
        const bool indexed = mesh.indexBuffer.IsValid() && mesh.indexCount > 0;
        ok = commands.SetVertexBuffer(mesh.vertexBuffer) &&
             (indexed ? commands.SetIndexBuffer(mesh.indexBuffer) &&
                            commands.DrawIndexed({mesh.indexCount, count, 0u, 0, 0u})
                      : commands.Draw({mesh.vertexCount, count, 0u, 0u}));
        if (!ok)
            break;
        ++diag.depthPrepassDrawCalls;
        if (instanced)
        {
            ++diag.instancedDrawCalls;
            diag.instancedDrawItems += count;
        }
    }
}

void ForgetDepthPrepassAlbedo(Impl& impl, Gfx::TextureHandle texture) noexcept
{
    auto& sets = impl.depthPrepass.albedoSets;
    const auto reads = [&](const DepthPrepassResources::AlbedoSet& entry) {
        return Same(entry.albedo, texture);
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

void DestroyDepthPrepassResources(Impl& impl) noexcept
{
    auto& prepass = impl.depthPrepass;
    if (impl.graphics)
    {
        auto& gfx = *impl.graphics;
        for (const auto& entry : prepass.albedoSets)
        {
            if (entry.set.IsValid())
                gfx.DestroyBindingSet(entry.set);
        }
        for (const auto& set : prepass.plainSets)
        {
            if (set.IsValid())
                gfx.DestroyBindingSet(set);
        }
        for (const auto& entry : prepass.pipelines)
        {
            if (entry.handle.IsValid())
                gfx.DestroyPipeline(entry.handle);
        }
        for (const auto& layout : prepass.layouts)
        {
            if (layout.IsValid())
                gfx.DestroyBindingLayout(layout);
        }
        if (prepass.alphaPS.IsValid())
            gfx.DestroyShader(prepass.alphaPS);
    }
    prepass = {};
}

} // namespace SagaEngine::Render::Backend
