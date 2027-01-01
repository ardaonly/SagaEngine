// SPDX-License-Identifier: MPL-2.0
/// @file DiligentSceneRecordDraws.cpp
/// @brief Recording the scene's draws and the sky, and rendering the scene graph
///        into a frame.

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

constexpr std::size_t kShadowInput = 4u;

constexpr std::size_t kVolumetricFogInput = 11u;

constexpr std::size_t kLocalShadowInput = 14u;
constexpr std::size_t kIrradianceInput = 15u; // red, green and blue
constexpr std::size_t kDecalPictureInput = 18u;
static_assert(kIrradianceInput + 3u == kDecalPictureInput &&
              kDecalPictureInput + 1u == kSceneTextureCount);

static_assert(kPrevBonesSlot == 41u);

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

static_assert(sizeof(GpuFrameConstants) <= Gfx::kMaxGraphicsInlineConstantBytes);
static_assert(sizeof(GpuBoneConstants) <= Gfx::kMaxGraphicsInlineConstantBytes);
static_assert(sizeof(GpuFrameConstants) % 16u == 0u && sizeof(GpuObjectConstants) % 16u == 0u);

[[nodiscard]] bool Same(const Gfx::GraphicsHandle& a, const Gfx::GraphicsHandle& b) noexcept
{
    return a.index == b.index && a.generation == b.generation;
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
