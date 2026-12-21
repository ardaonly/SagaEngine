// SPDX-License-Identifier: MPL-2.0
/// @file DiligentTemporalAAPass.cpp
/// @brief Temporal anti-aliasing: the camera moves by less than a pixel
///        each frame along a Halton sequence, the opaque draws write how
///        far each pixel moved, and one render graph pass after the
///        transparent draws blends the scene into a history along that
///        motion and sharpens the result back into the scene colour, before
///        bloom and tone mapping read it. Motion blur without temporal
///        anti-aliasing has the opaque draws write the same motion, with
///        no jitter and no history.

#include "SagaEngine/Core/Profiling/ProfilerMacros.h"
#include "SagaEngine/Render/Backend/Diligent/DiligentRenderBackendPrivate.h"

#include <algorithm>
#include <array>
#include <string>
#include <utility>

#include "DiligentTemporalAAShaders.inl"

namespace SagaEngine::Render::Backend
{

namespace
{

constexpr std::uint32_t kConstantsSlot = 0u;
// The resolve: this frame's colour, depth and motion, the history with
// its sampler in the next slot, the history's depth, and what it writes.
constexpr std::uint32_t kColorSlot = 1u;
constexpr std::uint32_t kDepthSlot = 2u;
constexpr std::uint32_t kVelocitySlot = 3u;
constexpr std::uint32_t kHistorySlot = 4u;
constexpr std::uint32_t kHistorySamplerSlot = 5u;
constexpr std::uint32_t kHistoryDepthSlot = 6u;
constexpr std::uint32_t kWrittenSlot = 7u;
constexpr std::uint32_t kWrittenDepthSlot = 8u;
// The sharpening reads the history just written.
constexpr std::uint32_t kResolvedSlot = 1u;

/// How many jitter samples the camera cycles through, how much of this
/// frame goes into the history, how many deviations around a pixel's
/// colours the history may lie, and how hard the result is sharpened.
constexpr std::uint32_t kJitterSamples = 8u;
constexpr float kBlend = 0.1f;
constexpr float kClipWidth = 1.25f;
constexpr float kSharpen = -1.0f / 7.0f;

/// Mirrors cbuffer SagaConstants0 of the resolve.
struct ResolveConstants
{
    GpuFloat4x4 invViewProj{};
    GpuFloat4x4 unjitteredViewProj{};
    GpuFloat4x4 prevViewProj{};
    GpuFloat4 size{};
    GpuFloat4 params{};
};

/// Mirrors cbuffer SagaConstants0 of the sharpening.
struct SharpenConstants
{
    GpuFloat4 sharpen{};
};

void Store(GpuFloat4x4& dst, const ::SagaEngine::Math::Mat4& src) noexcept
{
    std::copy(src.Data(), src.Data() + 16, dst.m);
}

/// The radical inverse of `index` in `base`: a point in [0, 1) that the
/// earlier ones leave room for.
[[nodiscard]] float Halton(std::uint32_t index, std::uint32_t base) noexcept
{
    float result = 0.0f;
    float fraction = 1.0f;
    while (index > 0u)
    {
        fraction /= static_cast<float>(base);
        result += fraction * static_cast<float>(index % base);
        index /= base;
    }
    return result;
}

[[nodiscard]] Gfx::GraphicsBindingLayoutSlot Slot(std::uint32_t slot,
                                                  Gfx::GraphicsBindingType type,
                                                  Gfx::GraphicsShaderStageFlags stages,
                                                  std::uint32_t constantBytes = 0u)
{
    Gfx::GraphicsBindingLayoutSlot entry{};
    entry.slot = slot;
    entry.stableId = slot + 1u;
    entry.type = type;
    entry.stages = stages;
    entry.frequency = Gfx::GraphicsBindingFrequency::Pass;
    entry.constantBytes = constantBytes;
    return entry;
}

[[nodiscard]] Gfx::GraphicsBindingLayoutDesc ResolveLayout()
{
    using Type = Gfx::GraphicsBindingType;
    constexpr auto compute = Gfx::kGraphicsShaderStageCompute;
    Gfx::GraphicsBindingLayoutDesc layout{};
    layout.debugName = "TemporalAAResolveLayout";
    layout.slots.push_back(
        Slot(kConstantsSlot, Type::InlineConstants, compute, sizeof(ResolveConstants)));
    for (const auto slot : {kColorSlot, kDepthSlot, kVelocitySlot})
        layout.slots.push_back(Slot(slot, Type::SampledTexture, compute));
    auto history = Slot(kHistorySlot, Type::SampledTexture, compute);
    history.pairedSamplerSlot = kHistorySamplerSlot;
    layout.slots.push_back(history);
    layout.slots.push_back(Slot(kHistorySamplerSlot, Type::Sampler, compute));
    layout.slots.push_back(Slot(kHistoryDepthSlot, Type::SampledTexture, compute));
    layout.slots.push_back(Slot(kWrittenSlot, Type::StorageTexture, compute));
    layout.slots.push_back(Slot(kWrittenDepthSlot, Type::StorageTexture, compute));
    return layout;
}

[[nodiscard]] Gfx::GraphicsBindingLayoutDesc SharpenLayout()
{
    using Type = Gfx::GraphicsBindingType;
    constexpr auto fragment = Gfx::kGraphicsShaderStageFragment;
    Gfx::GraphicsBindingLayoutDesc layout{};
    layout.debugName = "TemporalAASharpenLayout";
    layout.slots.push_back(
        Slot(kConstantsSlot, Type::InlineConstants, fragment, sizeof(SharpenConstants)));
    layout.slots.push_back(Slot(kResolvedSlot, Type::SampledTexture, fragment));
    return layout;
}

[[nodiscard]] Gfx::ShaderHandle Compile(Gfx::IGraphicsBackend& gfx,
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

/// The shaders, their layouts, pipelines and sampler. Made the first time
/// temporal anti-aliasing runs.
[[nodiscard]] bool EnsureSharedResources(DiligentBackendState& impl)
{
    auto& taa = impl.temporalAA;
    if (taa.sharedReady)
        return true;
    if (taa.sharedFailed || !impl.toneMap.vertexShader.IsValid())
        return false;

    namespace Shaders = TemporalAAShaders;
    auto& gfx = *impl.graphics;
    taa.resolveCS = Compile(gfx,
                            "TemporalAAResolve.cs",
                            Gfx::ShaderStage::Compute,
                            std::string(Shaders::kCommonHLSL) + Shaders::kResolveCS);
    taa.sharpenPS = Compile(gfx,
                            "TemporalAASharpen.ps",
                            Gfx::ShaderStage::Fragment,
                            std::string(Shaders::kFullscreenInput) + Shaders::kCommonHLSL +
                                Shaders::kSharpenPS);
    taa.resolveLayout = gfx.CreateBindingLayout(ResolveLayout());
    taa.sharpenLayout = gfx.CreateBindingLayout(SharpenLayout());
    Gfx::SamplerDesc sampler{};
    sampler.debugName = "TemporalAASampler";
    taa.sampler = gfx.CreateSampler(sampler);

    if (taa.resolveCS.IsValid() && taa.resolveLayout.IsValid())
        taa.resolve = gfx.CreatePipeline(
            Gfx::MakeComputePipelineDesc("TemporalAAResolve", taa.resolveCS, taa.resolveLayout));
    if (taa.sharpenPS.IsValid() && taa.sharpenLayout.IsValid())
    {
        Gfx::PipelineDesc desc{};
        desc.debugName = "TemporalAASharpen";
        desc.vertexShader = impl.toneMap.vertexShader;
        desc.fragmentShader = taa.sharpenPS;
        desc.colorFormat = Gfx::ResourceFormat::Rgba16Float;
        desc.depthFormat = Gfx::ResourceFormat::Unknown;
        desc.depthTest = false;
        desc.depthWrite = false;
        desc.cullMode = Gfx::CullMode::None;
        desc.bindingLayout = taa.sharpenLayout;
        taa.sharpen = gfx.CreatePipeline(desc);
    }

    taa.sharedReady = taa.resolve.IsValid() && taa.sharpen.IsValid() && taa.sampler.IsValid();
    if (!taa.sharedReady)
    {
        // Remembered, so a device that cannot build them is not asked again
        // every frame; the frame is then drawn without anti-aliasing.
        LOG_CAT_ERROR(Render, "Temporal AA: failed to create the shaders or pipelines");
        taa.sharedFailed = true;
    }
    return taa.sharedReady;
}

/// Forgets every frame drawn so far, so the next one starts the history.
void ForgetHistory(TemporalAAResources& taa) noexcept
{
    taa.historyValid = false;
    taa.previousViewProjValid = false;
    taa.jitterIndex = 0;
    taa.frames = 0;
    taa.entities.clear();
}

/// Frees the histories and the sets that read them, keeping the velocity.
void ReleaseHistories(DiligentBackendState& impl) noexcept
{
    auto& taa = impl.temporalAA;
    if (impl.graphics)
    {
        for (const auto set : {taa.resolveInputs[0],
                               taa.resolveInputs[1],
                               taa.sharpenInputs[0],
                               taa.sharpenInputs[1]})
        {
            if (set.IsValid())
                impl.graphics->DestroyBindingSet(set);
        }
        for (const auto texture :
             {taa.history[0], taa.history[1], taa.historyDepth[0], taa.historyDepth[1]})
        {
            if (texture.IsValid())
                impl.graphics->DestroyTexture(texture);
        }
    }
    taa.resolveInputs = {};
    taa.sharpenInputs = {};
    taa.history = {};
    taa.historyDepth = {};
    taa.current = 0;
    taa.historyValid = false;
}

void ReleaseTargets(DiligentBackendState& impl) noexcept
{
    auto& taa = impl.temporalAA;
    ReleaseHistories(impl);
    if (impl.graphics && taa.velocity.IsValid())
        impl.graphics->DestroyTexture(taa.velocity);
    taa.velocity = {};
    taa.sceneColor = {};
    taa.sceneDepth = {};
    taa.width = 0;
    taa.height = 0;
    taa.current = 0;
    ForgetHistory(taa);
}

void AddTexture(Gfx::GraphicsBindingSetDesc& desc, std::uint32_t slot, Gfx::TextureHandle texture)
{
    Gfx::GraphicsBindingResourceRef ref{};
    ref.slot = slot;
    ref.stableId = slot + 1u;
    ref.kind = Gfx::GraphicsResourceKind::Texture;
    ref.handle = texture;
    desc.resources.push_back(ref);
}

[[nodiscard]] bool Same(const Gfx::GraphicsHandle& a, const Gfx::GraphicsHandle& b) noexcept
{
    return a.index == b.index && a.generation == b.generation;
}

/// The velocity at the scene's size and, with `histories`, the histories
/// and the sets that read the scene into them, made again when the scene's
/// targets change. Without `histories` the histories are freed.
[[nodiscard]] bool EnsureTargets(DiligentBackendState& impl, bool histories)
{
    auto& taa = impl.temporalAA;
    const auto& scene = impl.hdrTarget;
    if (!taa.velocity.IsValid() || taa.width != scene.width || taa.height != scene.height ||
        !Same(taa.sceneColor, scene.color) || !Same(taa.sceneDepth, scene.depth))
    {
        ReleaseTargets(impl);
        Gfx::TextureDesc desc{};
        desc.width = scene.width;
        desc.height = scene.height;
        desc.format = Gfx::ResourceFormat::Rgba16Float;
        desc.debugName = "TemporalAAVelocity";
        desc.usage = Gfx::TextureUsageFlags::RenderTarget | Gfx::TextureUsageFlags::Sampled;
        taa.velocity = impl.graphics->CreateTexture(desc);
        if (!taa.velocity.IsValid())
        {
            LOG_CAT_ERROR(Render, "Temporal AA: failed to create the velocity target");
            return false;
        }
        taa.width = scene.width;
        taa.height = scene.height;
        taa.sceneColor = scene.color;
        taa.sceneDepth = scene.depth;
    }
    if (!histories)
    {
        ReleaseHistories(impl);
        return true;
    }
    if (taa.history[0].IsValid())
        return true;

    auto& gfx = *impl.graphics;
    Gfx::TextureDesc desc{};
    desc.width = scene.width;
    desc.height = scene.height;
    desc.usage = Gfx::TextureUsageFlags::Storage | Gfx::TextureUsageFlags::Sampled;
    bool ok = true;
    for (std::size_t i = 0; ok && i < taa.history.size(); ++i)
    {
        desc.format = Gfx::ResourceFormat::Rgba16Float;
        desc.debugName = i == 0 ? "TemporalAAHistory0" : "TemporalAAHistory1";
        taa.history[i] = gfx.CreateTexture(desc);
        desc.format = Gfx::ResourceFormat::R32Float;
        desc.debugName = i == 0 ? "TemporalAAHistoryDepth0" : "TemporalAAHistoryDepth1";
        taa.historyDepth[i] = gfx.CreateTexture(desc);
        ok = taa.history[i].IsValid() && taa.historyDepth[i].IsValid();
    }
    // Set i writes history i and reads the other one.
    for (std::size_t i = 0; ok && i < taa.history.size(); ++i)
    {
        const std::size_t read = i ^ 1u;
        Gfx::GraphicsBindingSetDesc resolve{};
        resolve.debugName = "TemporalAAResolveInputs";
        resolve.layout = taa.resolveLayout;
        AddTexture(resolve, kColorSlot, scene.color);
        AddTexture(resolve, kDepthSlot, scene.depth);
        AddTexture(resolve, kVelocitySlot, taa.velocity);
        AddTexture(resolve, kHistorySlot, taa.history[read]);
        Gfx::GraphicsBindingResourceRef sampler{};
        sampler.slot = kHistorySamplerSlot;
        sampler.stableId = kHistorySamplerSlot + 1u;
        sampler.kind = Gfx::GraphicsResourceKind::Sampler;
        sampler.handle = taa.sampler;
        resolve.resources.push_back(sampler);
        AddTexture(resolve, kHistoryDepthSlot, taa.historyDepth[read]);
        AddTexture(resolve, kWrittenSlot, taa.history[i]);
        AddTexture(resolve, kWrittenDepthSlot, taa.historyDepth[i]);
        taa.resolveInputs[i] = gfx.CreateBindingSet(resolve);

        Gfx::GraphicsBindingSetDesc sharpen{};
        sharpen.debugName = "TemporalAASharpenInputs";
        sharpen.layout = taa.sharpenLayout;
        AddTexture(sharpen, kResolvedSlot, taa.history[i]);
        taa.sharpenInputs[i] = gfx.CreateBindingSet(sharpen);
        ok = taa.resolveInputs[i].IsValid() && taa.sharpenInputs[i].IsValid();
    }
    if (!ok)
    {
        LOG_CAT_ERROR(Render, "Temporal AA: failed to create its targets or their sets");
        ReleaseTargets(impl);
        return false;
    }
    return true;
}

[[nodiscard]] bool DrawSharpened(Gfx::GraphicsCommandList& commands,
                                 const TemporalAAResources& taa,
                                 Gfx::TextureHandle target,
                                 std::uint32_t written)
{
    Gfx::GraphicsRenderPassDesc pass{};
    pass.colorCount = 1u;
    pass.colors[0].target = target;
    pass.colors[0].load = Gfx::GraphicsLoadOp::DontCare;
    Gfx::GraphicsViewport viewport{};
    viewport.width = static_cast<float>(taa.width);
    viewport.height = static_cast<float>(taa.height);
    return commands.BeginRenderPass(pass) && commands.SetViewport(viewport) &&
           commands.SetPipeline(taa.sharpen) &&
           commands.SetBindingSet(taa.sharpenInputs[written]) &&
           commands.SetConstants(kConstantsSlot, SharpenConstants{{kSharpen, 0.0f, 0.0f, 0.0f}}) &&
           commands.Draw({3u, 1u, 0u, 0u}) && commands.EndRenderPass();
}

} // namespace

void ForgetTemporalAAHistory(DiligentBackendState& impl) noexcept
{
    ForgetHistory(impl.temporalAA);
}

bool PrepareTemporalAA(DiligentBackendState& impl,
                       const Quality::AntiAliasingQuality& quality,
                       bool motion,
                       Scene::Camera& camera,
                       TemporalAAFrame& frame)
{
    frame = {};
    auto& taa = impl.temporalAA;
    const bool resolve = quality.mode == Quality::AntiAliasingMode::Taa;
    if ((!resolve && !motion) || !impl.graphics || !impl.hdrTarget.color.IsValid() ||
        !impl.hdrTarget.depth.IsValid())
    {
        ForgetHistory(taa);
        return false;
    }
    // A second view this frame would blend into the first one's history,
    // or move by the first one's motion.
    if (taa.usedThisFrame)
        return false;
    if ((resolve && !EnsureSharedResources(impl)) || !EnsureTargets(impl, resolve))
    {
        ForgetHistory(taa);
        return false;
    }
    taa.usedThisFrame = true;

    // Motion alone: the camera stays as given and nothing is resolved, so
    // the history starts afresh once temporal anti-aliasing runs again.
    if (!resolve)
    {
        taa.historyValid = false;
        taa.jitterIndex = 0;
        taa.frames = 0;
        taa.resolved = false;
        frame.unjitteredViewProj = camera.viewProj;
        if (!camera.viewProj.InverseChecked(frame.invViewProj))
            frame.invViewProj = ::SagaEngine::Math::Mat4::Identity();
        frame.previousViewProj = taa.previousViewProjValid ? taa.previousViewProj
                                                           : frame.unjitteredViewProj;
        frame.active = true;
        return true;
    }

    // A history that starts afresh starts the jitter afresh too, so the same
    // frames are drawn the same way.
    if (!taa.historyValid)
        taa.jitterIndex = 0;
    const std::uint32_t sample = taa.jitterIndex % kJitterSamples + 1u;
    taa.jitterIndex = (taa.jitterIndex + 1u) % kJitterSamples;
    frame.jitterX = Halton(sample, 2u) - 0.5f;
    frame.jitterY = Halton(sample, 3u) - 0.5f;

    // In clip space a pixel is two over the size; down the screen is down
    // in UV but up in clip space.
    frame.unjitteredViewProj = camera.viewProj;
    const auto shift = ::SagaEngine::Math::Mat4::FromTranslation(
        {2.0f * frame.jitterX / static_cast<float>(taa.width),
         -2.0f * frame.jitterY / static_cast<float>(taa.height),
         0.0f});
    camera.projection = shift * camera.projection;
    camera.viewProj = shift * camera.viewProj;
    if (!camera.viewProj.InverseChecked(frame.invViewProj))
        frame.invViewProj = ::SagaEngine::Math::Mat4::Identity();
    frame.previousViewProj = taa.previousViewProjValid ? taa.previousViewProj
                                                       : frame.unjitteredViewProj;
    frame.historyValid = taa.historyValid;
    frame.write = taa.current ^ 1u;
    // XeGTAO's noise runs over 64 frames.
    frame.noiseIndex = taa.frames;
    taa.frames = (taa.frames + 1u) % 64u;
    frame.active = true;
    frame.resolve = true;
    taa.resolved = false;
    return true;
}

const EntityMotionHistory* PreviousMotion(const DiligentBackendState& impl,
                                          std::uint64_t entity) noexcept
{
    if (entity == static_cast<std::uint64_t>(World::RenderEntityId::kInvalid))
        return nullptr;
    const auto found = impl.temporalAA.entities.find(entity);
    return found == impl.temporalAA.entities.end() ? nullptr : &found->second;
}

void AddTemporalAAPasses(DiligentBackendState& impl,
                         const TemporalAAFrame& frame,
                         RG::RGResourceId color,
                         RG::RGResourceId depth,
                         RG::RGResourceId velocity)
{
    auto& taa = impl.temporalAA;
    ResolveConstants constants{};
    Store(constants.invViewProj, frame.invViewProj);
    Store(constants.unjitteredViewProj, frame.unjitteredViewProj);
    Store(constants.prevViewProj, frame.previousViewProj);
    constants.size = {static_cast<float>(taa.width),
                      static_cast<float>(taa.height),
                      1.0f / static_cast<float>(taa.width),
                      1.0f / static_cast<float>(taa.height)};
    constants.params = {frame.historyValid ? 1.0f : 0.0f, kBlend, kClipWidth, 0.0f};

    auto& graph = impl.frameGraph;
    const std::uint32_t write = frame.write;
    const std::uint32_t read = write ^ 1u;
    const auto history = graph.ImportTexture("TemporalAAHistory", taa.history[write]);
    const auto historyDepth = graph.ImportTexture("TemporalAAHistoryDepth",
                                                  taa.historyDepth[write]);
    const auto previous = graph.ImportTexture("TemporalAAPreviousHistory", taa.history[read]);
    const auto previousDepth = graph.ImportTexture("TemporalAAPreviousHistoryDepth",
                                                   taa.historyDepth[read]);
    // The scene colour is read and then drawn over, so the pass keeps its
    // place after the transparent draws.
    graph.AddPass("TemporalAA",
                  {{color, RG::RGAccess::ReadWrite},
                   {depth, RG::RGAccess::Read},
                   {velocity, RG::RGAccess::Read},
                   {previous, RG::RGAccess::Read},
                   {previousDepth, RG::RGAccess::Read}},
                  {{history, RG::RGAccess::Write}, {historyDepth, RG::RGAccess::Write}},
                  [&taa, &diagnostics = impl.currentFrameDiagnostics, constants, write, color](
                      RG::RGPassContext& context) {
                      SAGA_PROFILE_BLOCK("Render::TemporalAA");
                      auto& commands = context.Commands();
                      if (!commands.BeginComputePass())
                          return;
                      bool ok = commands.SetPipeline(taa.resolve) &&
                                commands.SetBindingSet(taa.resolveInputs[write]) &&
                                commands.SetConstants(kConstantsSlot, constants) &&
                                commands.Dispatch((taa.width + 7u) / 8u,
                                                  (taa.height + 7u) / 8u,
                                                  1u);
                      ok = commands.EndComputePass() && ok;
                      // The history stays valid once resolved, even if the
                      // sharpening fails.
                      taa.resolved = ok;
                      ok = ok && DrawSharpened(commands, taa, context.Texture(color), write);
                      if (ok)
                          ++diagnostics.temporalAAPassExecuted;
                  });
}

void FinishTemporalAAFrame(DiligentBackendState& impl,
                           const TemporalAAFrame& frame,
                           const std::vector<const Scene::DrawItem*>& drawn)
{
    if (!frame.active)
        return;
    auto& taa = impl.temporalAA;
    taa.previousViewProj = frame.unjitteredViewProj;
    taa.previousViewProjValid = true;
    taa.historyValid = taa.resolved;
    if (taa.resolved)
        taa.current = frame.write;

    // What is not drawn this frame has no motion next frame.
    std::unordered_map<std::uint64_t, EntityMotionHistory> entities;
    entities.reserve(drawn.size());
    for (const auto* item : drawn)
    {
        const auto entity = static_cast<std::uint64_t>(item->entity);
        if (item->entity == World::RenderEntityId::kInvalid || entities.count(entity) != 0u)
            continue;
        auto& history = entities[entity];
        history.model = item->model;
        if (item->boneMatrices && item->boneCount > 0u)
            history.bones.assign(item->boneMatrices, item->boneMatrices + 16u * item->boneCount);
    }
    taa.entities = std::move(entities);
}

void DestroyTemporalAAResources(DiligentBackendState& impl, bool everything) noexcept
{
    ReleaseTargets(impl);
    if (!everything)
        return;
    auto& taa = impl.temporalAA;
    if (impl.graphics)
    {
        auto& gfx = *impl.graphics;
        for (const auto pipeline : {taa.resolve, taa.sharpen})
        {
            if (pipeline.IsValid())
                gfx.DestroyPipeline(pipeline);
        }
        for (const auto layout : {taa.resolveLayout, taa.sharpenLayout})
        {
            if (layout.IsValid())
                gfx.DestroyBindingLayout(layout);
        }
        for (const auto shader : {taa.resolveCS, taa.sharpenPS})
        {
            if (shader.IsValid())
                gfx.DestroyShader(shader);
        }
        if (taa.sampler.IsValid())
            gfx.DestroySampler(taa.sampler);
    }
    taa = {};
}

} // namespace SagaEngine::Render::Backend
