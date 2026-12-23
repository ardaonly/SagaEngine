// SPDX-License-Identifier: MPL-2.0
/// @file DiligentParticlePass.cpp
/// @brief GPU particles. Each emitter owns a run of slots in one state
///        texture; a slot holds where its particle was born and which birth
///        it holds. A compute pass updates the slots whose particle was born
///        since the last frame, and the transparent pass draws a camera-facing
///        square for each slot, working out where the particle is from its
///        age. Where a particle is follows from the emitter's time alone.

#include "SagaEngine/Core/Profiling/ProfilerMacros.h"
#include "SagaEngine/Render/Backend/Diligent/DiligentScenePasses.h"

#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

#include "DiligentParticleShaders.inl"

namespace SagaEngine::Render::Backend
{

namespace
{

using Impl = DiligentBackendState;
using ::SagaEngine::Math::Mat4;
using ::SagaEngine::Math::Vec3;

/// Slots across the state texture; the update and the draw find a slot's
/// texel by it.
constexpr std::uint32_t kStateWidth = 256u;
constexpr std::uint32_t kThreads = 64u;

// The update's slots: its constants as SagaConstants1, the state as
// SagaStorage2.
constexpr std::uint32_t kUpdateConstantsSlot = 1u;
constexpr std::uint32_t kUpdateStateSlot = 2u;

// The draw's slots: the frame as SagaConstants0, the emitter as
// SagaConstants1, the state as SagaTexture2, the shape as SagaTexture3 with
// its sampler, and the fog's grid as SagaTexture5 with its sampler.
constexpr std::uint32_t kFrameSlot = 0u;
constexpr std::uint32_t kEmitterSlot = 1u;
constexpr std::uint32_t kStateSlot = 2u;
constexpr std::uint32_t kShapeSlot = 3u;
constexpr std::uint32_t kShapeSamplerSlot = 4u;
constexpr std::uint32_t kFogSlot = 5u;
constexpr std::uint32_t kFogSamplerSlot = 6u;

static_assert(sizeof(GpuParticleConstants) <= Gfx::kMaxGraphicsInlineConstantBytes);

[[nodiscard]] bool Same(const Gfx::GraphicsHandle& a, const Gfx::GraphicsHandle& b) noexcept
{
    return a.index == b.index && a.generation == b.generation;
}

[[nodiscard]] GpuFloat4 F4(const Vec3& v, float w) noexcept
{
    return {v.x, v.y, v.z, w};
}

[[nodiscard]] GpuFloat4 F4(const float (&v)[4]) noexcept
{
    return {v[0], v[1], v[2], v[3]};
}

[[nodiscard]] Gfx::GraphicsBindingLayoutSlot ConstantsSlot(std::uint32_t slot,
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
    return constants;
}

[[nodiscard]] Gfx::GraphicsBindingLayoutSlot TextureSlot(std::uint32_t slot,
                                                         Gfx::GraphicsShaderStageFlags stages,
                                                         std::uint32_t sampler)
{
    Gfx::GraphicsBindingLayoutSlot texture{};
    texture.slot = slot;
    texture.stableId = slot + 1u;
    texture.type = Gfx::GraphicsBindingType::SampledTexture;
    texture.stages = stages;
    texture.frequency = Gfx::GraphicsBindingFrequency::Material;
    texture.pairedSamplerSlot = sampler;
    return texture;
}

[[nodiscard]] Gfx::GraphicsBindingLayoutSlot SamplerSlot(std::uint32_t slot)
{
    Gfx::GraphicsBindingLayoutSlot sampler{};
    sampler.slot = slot;
    sampler.stableId = slot + 1u;
    sampler.type = Gfx::GraphicsBindingType::Sampler;
    sampler.stages = Gfx::kGraphicsShaderStageFragment;
    sampler.frequency = Gfx::GraphicsBindingFrequency::Material;
    return sampler;
}

void AddResource(Gfx::GraphicsBindingSetDesc& desc,
                 std::uint32_t slot,
                 Gfx::GraphicsResourceKind kind,
                 Gfx::GraphicsHandle handle)
{
    Gfx::GraphicsBindingResourceRef ref{};
    ref.slot = slot;
    ref.stableId = slot + 1u;
    ref.kind = kind;
    ref.handle = handle;
    desc.resources.push_back(ref);
}

[[nodiscard]] std::string ParticleDefines()
{
    return "#define SAGA_PARTICLES 1\n#define SAGA_STATE_WIDTH " + std::to_string(kStateWidth) +
           "u\n";
}

[[nodiscard]] Gfx::ShaderHandle Compile(Gfx::IGraphicsBackend& gfx,
                                        const char* name,
                                        const char* identity,
                                        Gfx::ShaderStage stage,
                                        std::string source)
{
    Gfx::ShaderDesc desc{};
    desc.debugName = name;
    desc.sourceIdentity = identity;
    desc.stage = stage;
    desc.source = std::move(source);
    const auto shader = gfx.CreateShader(desc);
    if (!shader.IsValid())
        LOG_CAT_ERROR(Render, (std::string("Particles: failed to compile ") + name).c_str());
    return shader;
}

/// Makes the shaders, layouts, update pipeline and sampler once.
[[nodiscard]] bool EnsureShared(Impl& impl)
{
    auto& particles = impl.particles;
    if (particles.ready)
        return true;
    if (particles.failed || !impl.graphics)
        return false;
    auto& gfx = *impl.graphics;

    const std::string defines = ParticleDefines();
    particles.updateCS = Compile(gfx,
                                 "Particle Update CS",
                                 "SagaEngine/Render/ParticleUpdate.cs",
                                 Gfx::ShaderStage::Compute,
                                 defines + ParticleShaders::kParticleCommonHLSL +
                                     ParticleShaders::kParticleUpdateCS);
    const std::string scene = defines + SceneCommonShaderSource();
    particles.drawVS = Compile(gfx,
                               "Particle VS",
                               "SagaEngine/Render/Particle.vs",
                               Gfx::ShaderStage::Vertex,
                               scene + ParticleShaders::kParticleCommonHLSL +
                                   ParticleShaders::kParticleVSBody);
    particles.drawPS = Compile(gfx,
                               "Particle PS",
                               "SagaEngine/Render/Particle.ps",
                               Gfx::ShaderStage::Fragment,
                               scene + SceneFogShaderSource(kFogSlot) +
                                   ParticleShaders::kParticleCommonHLSL +
                                   ParticleShaders::kParticlePSBody);

    Gfx::GraphicsBindingLayoutDesc update{};
    update.debugName = "ParticleUpdateLayout";
    update.slots.push_back(ConstantsSlot(kUpdateConstantsSlot,
                                         Gfx::kGraphicsShaderStageCompute,
                                         Gfx::GraphicsBindingFrequency::Draw,
                                         sizeof(GpuParticleConstants)));
    Gfx::GraphicsBindingLayoutSlot storage{};
    storage.slot = kUpdateStateSlot;
    storage.stableId = kUpdateStateSlot + 1u;
    storage.type = Gfx::GraphicsBindingType::StorageTexture;
    storage.stages = Gfx::kGraphicsShaderStageCompute;
    storage.frequency = Gfx::GraphicsBindingFrequency::Pass;
    update.slots.push_back(storage);
    particles.updateLayout = gfx.CreateBindingLayout(update);

    constexpr auto kBothStages = Gfx::kGraphicsShaderStageVertex |
                                 Gfx::kGraphicsShaderStageFragment;
    Gfx::GraphicsBindingLayoutDesc draw{};
    draw.debugName = "ParticleDrawLayout";
    draw.slots.push_back(ConstantsSlot(
        kFrameSlot, kBothStages, Gfx::GraphicsBindingFrequency::Pass, sizeof(GpuFrameConstants)));
    draw.slots.push_back(ConstantsSlot(kEmitterSlot,
                                       kBothStages,
                                       Gfx::GraphicsBindingFrequency::Draw,
                                       sizeof(GpuParticleConstants)));
    draw.slots.push_back(
        TextureSlot(kStateSlot, Gfx::kGraphicsShaderStageVertex, Gfx::kInvalidGraphicsBindingSlot));
    auto shape = TextureSlot(kShapeSlot, Gfx::kGraphicsShaderStageFragment, kShapeSamplerSlot);
    // An emitter without a texture reads the adapter's white texture.
    shape.required = false;
    shape.fallbackPolicy = Gfx::GraphicsBindingFallbackPolicy::OptionalSampledTexture;
    draw.slots.push_back(shape);
    draw.slots.push_back(SamplerSlot(kShapeSamplerSlot));
    draw.slots.push_back(TextureSlot(kFogSlot, Gfx::kGraphicsShaderStageFragment, kFogSamplerSlot));
    draw.slots.push_back(SamplerSlot(kFogSamplerSlot));
    particles.drawLayout = gfx.CreateBindingLayout(draw);

    if (particles.updateCS.IsValid() && particles.updateLayout.IsValid())
        particles.updatePipeline = gfx.CreatePipeline(Gfx::MakeComputePipelineDesc(
            "ParticleUpdate", particles.updateCS, particles.updateLayout));

    Gfx::SamplerDesc sampler{};
    sampler.debugName = "ParticleShapeSampler";
    sampler.addressU = Gfx::AddressMode::ClampToEdge;
    sampler.addressV = Gfx::AddressMode::ClampToEdge;
    sampler.addressW = Gfx::AddressMode::ClampToEdge;
    particles.sampler = gfx.CreateSampler(sampler);

    const bool ok = particles.drawVS.IsValid() && particles.drawPS.IsValid() &&
                    particles.drawLayout.IsValid() && particles.updatePipeline.IsValid() &&
                    particles.sampler.IsValid();
    if (!ok)
    {
        LOG_CAT_ERROR(Render, "Particles: failed to create their shaders, layouts or pipeline");
        DestroyParticleResources(impl);
        impl.particles.failed = true;
        return false;
    }
    particles.ready = true;
    return true;
}

void DestroySets(Impl& impl) noexcept
{
    auto& particles = impl.particles;
    if (impl.graphics)
    {
        for (const auto& entry : particles.sets)
        {
            if (entry.set.IsValid())
                impl.graphics->DestroyBindingSet(entry.set);
        }
        if (particles.updateSet.IsValid())
            impl.graphics->DestroyBindingSet(particles.updateSet);
    }
    particles.sets.clear();
    particles.updateSet = {};
}

/// A state texture of at least `capacity` slots, whole rows of 256; a new
/// one drops every emitter's slots.
[[nodiscard]] bool EnsureState(Impl& impl, std::uint32_t capacity)
{
    auto& particles = impl.particles;
    const std::uint32_t rows = (capacity + kStateWidth - 1u) / kStateWidth;
    if (particles.state.IsValid() && particles.capacity == rows * kStateWidth)
        return true;
    DestroySets(impl);
    if (particles.state.IsValid())
        impl.graphics->DestroyTexture(particles.state);
    particles.state = {};
    particles.capacity = 0;
    particles.allocations.clear();

    Gfx::TextureDesc desc{};
    desc.debugName = "ParticleState";
    desc.width = kStateWidth;
    desc.height = rows;
    desc.format = Gfx::ResourceFormat::Rgba32Float;
    desc.usage = Gfx::TextureUsageFlags::Storage | Gfx::TextureUsageFlags::Sampled;
    particles.state = impl.graphics->CreateTexture(desc);
    if (!particles.state.IsValid())
    {
        LOG_CAT_ERROR(Render, "Particles: failed to create their state texture");
        return false;
    }
    Gfx::GraphicsBindingSetDesc set{};
    set.debugName = "ParticleUpdateInputs";
    set.layout = particles.updateLayout;
    AddResource(set, kUpdateStateSlot, Gfx::GraphicsResourceKind::Texture, particles.state);
    particles.updateSet = impl.graphics->CreateBindingSet(set);
    if (!particles.updateSet.IsValid())
    {
        impl.graphics->DestroyTexture(particles.state);
        particles.state = {};
        return false;
    }
    particles.capacity = rows * kStateWidth;
    return true;
}

/// How far from its emitter a particle can get: as fast and as long lived
/// as the variance lets it, pulled the whole way, plus half its size.
[[nodiscard]] float EmitterReach(const Scene::ParticleEmitterData& emitter) noexcept
{
    const float most = 1.0f + std::clamp(emitter.variance, 0.0f, 1.0f);
    const float life = emitter.lifetime * most;
    const float speed = std::max(emitter.speed, 0.0f) * most;
    const float pull = emitter.acceleration.Length();
    const float size = std::max(emitter.startSize, emitter.endSize) * most;
    return speed * life + 0.5f * pull * life * life + 0.5f * size;
}

/// How many slots an emitter needs: as many as are alive at once at its
/// rate, at most its own limit.
[[nodiscard]] std::uint32_t SlotsFor(const Scene::ParticleEmitterData& emitter) noexcept
{
    const float most = 1.0f + std::clamp(emitter.variance, 0.0f, 1.0f);
    const double alive = std::ceil(static_cast<double>(emitter.rate) *
                                   static_cast<double>(emitter.lifetime) * most);
    const auto limit = std::clamp<std::uint32_t>(emitter.maxParticles,
                                                 1u,
                                                 kSceneMaxParticlesPerEmitter);
    if (!(alive >= 1.0))
        return 1u;
    return alive >= static_cast<double>(limit) ? limit : static_cast<std::uint32_t>(alive);
}

/// The first run of `count` free slots below `capacity`, or capacity when
/// there is none.
[[nodiscard]] std::uint32_t FindRun(const ParticleResources& particles, std::uint32_t count)
{
    std::vector<std::pair<std::uint32_t, std::uint32_t>> used;
    for (const auto& [id, allocation] : particles.allocations)
    {
        (void)id;
        if (allocation.count > 0u)
            used.emplace_back(allocation.first, allocation.first + allocation.count);
    }
    std::sort(used.begin(), used.end());
    std::uint32_t first = 0;
    for (const auto& [start, end] : used)
    {
        if (start >= first + count)
            break;
        first = std::max(first, end);
    }
    return first + count <= particles.capacity ? first : particles.capacity;
}

[[nodiscard]] Gfx::TextureHandle AdapterTexture(const Impl& impl, TextureHandle handle) noexcept
{
    if (handle == TextureHandle::kInvalid)
        return {};
    const auto it = impl.textureCache.find(handle);
    return it != impl.textureCache.end() ? it->second.texture : Gfx::TextureHandle{};
}

[[nodiscard]] Gfx::PipelineHandle PipelineFor(Impl& impl, const SceneTarget& target, bool additive)
{
    auto& particles = impl.particles;
    for (const auto& entry : particles.pipelines)
    {
        if (entry.color == target.colorFormat && entry.depth == target.depthFormat &&
            entry.additive == additive)
            return entry.handle;
    }
    Gfx::PipelineDesc desc{};
    desc.debugName = "Particles";
    desc.vertexShader = particles.drawVS;
    desc.fragmentShader = particles.drawPS;
    desc.colorFormat = target.colorFormat;
    desc.depthFormat = target.depthFormat;
    desc.colorTargetCount = 1u;
    desc.depthTest = target.depthFormat != Gfx::ResourceFormat::Unknown;
    desc.depthWrite = false;
    desc.depthCompare = Gfx::DepthCompare::LessEqual;
    desc.cullMode = Gfx::CullMode::None;
    desc.alphaBlend = true;
    desc.blendMode = additive ? Gfx::BlendMode::Additive : Gfx::BlendMode::Premultiplied;
    desc.bindingLayout = particles.drawLayout;
    const auto pipeline = impl.graphics->CreatePipeline(desc);
    // A failed pipeline is remembered too, so it is not retried each frame.
    particles.pipelines.push_back({target.colorFormat, target.depthFormat, additive, pipeline});
    if (!pipeline.IsValid())
        LOG_CAT_ERROR(Render, "Particles: failed to create their pipeline");
    return pipeline;
}

[[nodiscard]] Gfx::BindingSetHandle SetFor(Impl& impl, Gfx::TextureHandle shape)
{
    auto& particles = impl.particles;
    const auto fog = VolumetricFogInput(impl);
    for (const auto& entry : particles.sets)
    {
        if (Same(entry.shape, shape) && Same(entry.fog, fog) && Same(entry.state, particles.state))
            return entry.set;
    }
    // A set that reads a fog grid or a state that is gone is dropped.
    std::erase_if(particles.sets, [&](const ParticleResources::DrawSet& entry) {
        const bool stale = !Same(entry.fog, fog) || !Same(entry.state, particles.state);
        if (stale && entry.set.IsValid())
            impl.graphics->DestroyBindingSet(entry.set);
        return stale;
    });
    Gfx::GraphicsBindingSetDesc desc{};
    desc.debugName = "ParticleDrawInputs";
    desc.layout = particles.drawLayout;
    AddResource(desc, kStateSlot, Gfx::GraphicsResourceKind::Texture, particles.state);
    if (shape.IsValid())
        AddResource(desc, kShapeSlot, Gfx::GraphicsResourceKind::Texture, shape);
    AddResource(desc, kShapeSamplerSlot, Gfx::GraphicsResourceKind::Sampler, particles.sampler);
    AddResource(desc, kFogSlot, Gfx::GraphicsResourceKind::Texture, fog);
    AddResource(desc,
                kFogSamplerSlot,
                Gfx::GraphicsResourceKind::Sampler,
                impl.sceneDraws.environmentSampler);
    const auto set = impl.graphics->CreateBindingSet(desc);
    if (set.IsValid())
        particles.sets.push_back({shape, fog, particles.state, set});
    return set;
}

} // namespace

void PrepareParticles(Impl& impl,
                      const std::vector<Scene::ParticleEmitterData>& emitters,
                      const Scene::Camera& camera)
{
    SAGA_PROFILE_BLOCK("Render::Particles");
    auto& particles = impl.particles;
    particles.draws.clear();
    const auto& quality = impl.quality.applied.particles;
    if (!quality.enabled || emitters.empty() || !impl.graphics || !EnsureShared(impl) ||
        !EnsureState(impl, quality.budget))
        return;
    auto& diag = impl.currentFrameDiagnostics;

    struct Candidate
    {
        const Scene::ParticleEmitterData* emitter = nullptr;
        float distanceSq = 0.0f;
        std::uint32_t slots = 0;
    };
    std::vector<Candidate> candidates;
    for (const auto& emitter : emitters)
    {
        if (emitter.id == 0u || !(emitter.rate > 0.0f) || !(emitter.lifetime > 0.0f) ||
            !std::isfinite(emitter.time))
        {
            ++diag.particleEmittersDropped;
            continue;
        }
        if (!camera.frustum.IntersectsSphere(emitter.position, EmitterReach(emitter)))
            continue;
        candidates.push_back(
            {&emitter, (emitter.position - camera.position).LengthSq(), SlotsFor(emitter)});
    }
    std::stable_sort(candidates.begin(),
                     candidates.end(),
                     [](const Candidate& a, const Candidate& b) {
                         return a.distanceSq < b.distanceSq;
                     });

    // An emitter missing from this frame and the one before gives its slots
    // back; nearer emitters then keep or take theirs first.
    std::erase_if(particles.allocations,
                  [&](const auto& entry) { return entry.second.lastFrame + 1u < particles.frame; });
    struct Taken
    {
        const Candidate* candidate = nullptr;
        std::uint32_t slots = 0;
        bool reset = false;
    };
    std::uint32_t left = particles.capacity;
    std::vector<Taken> taken;
    for (const auto& candidate : candidates)
    {
        const auto wanted = std::min(candidate.slots, left);
        if (wanted == 0u)
        {
            ++diag.particleEmittersDropped;
            continue;
        }
        left -= wanted;
        auto& allocation = particles.allocations[candidate.emitter->id];
        allocation.lastFrame = particles.frame;
        if (allocation.count == wanted)
        {
            taken.push_back({&candidate, wanted, false});
            continue;
        }
        allocation.count = 0;
        const auto first = FindRun(particles, wanted);
        if (first != particles.capacity)
        {
            allocation.first = first;
            allocation.count = wanted;
            taken.push_back({&candidate, wanted, true});
            continue;
        }
        // Too broken up: the emitters taken so far, and this one, take their
        // slots afresh, one after another; the others give theirs back.
        for (auto& [id, other] : particles.allocations)
        {
            (void)id;
            other.count = 0;
        }
        taken.push_back({&candidate, wanted, true});
        std::uint32_t next = 0;
        for (auto& entry : taken)
        {
            auto& moved = particles.allocations[entry.candidate->emitter->id];
            moved.first = next;
            moved.count = entry.slots;
            next += entry.slots;
            entry.reset = true;
        }
    }

    const float* view = camera.view.Data();
    // Column-major: the view's first two rows are the camera's right and up.
    const GpuFloat4 right{view[0], view[4], view[8], 0.0f};
    const GpuFloat4 up{view[1], view[5], view[9], 0.0f};
    for (const auto& [candidate, slots, reset] : taken)
    {
        const auto& emitter = *candidate->emitter;
        const auto& allocation = particles.allocations[emitter.id];
        Vec3 direction = emitter.direction;
        const float length = direction.Length();
        direction = length > 1.0e-6f ? direction * (1.0f / length) : Vec3{0.0f, 1.0f, 0.0f};
        ParticleResources::Draw draw{};
        auto& c = draw.constants;
        c.position = F4(emitter.position, emitter.time);
        c.direction = F4(direction, std::clamp(emitter.coneAngle, 0.0f, 3.14159265f));
        c.timing = {emitter.rate,
                    static_cast<float>(slots),
                    emitter.lifetime,
                    std::clamp(emitter.variance, 0.0f, 1.0f)};
        c.motion = {std::max(emitter.speed, 0.0f),
                    std::max(emitter.drag, 0.0f),
                    std::max(emitter.startSize, 0.0f),
                    std::max(emitter.endSize, 0.0f)};
        c.acceleration = F4(emitter.acceleration, emitter.lit ? 1.0f : 0.0f);
        c.startColor = F4(emitter.startColor);
        c.endColor = F4(emitter.endColor);
        c.slots = {static_cast<float>(allocation.first),
                   reset ? 1.0f : 0.0f,
                   static_cast<float>(emitter.seed & 0xffffffu),
                   std::max(emitter.duration, 0.0f)};
        draw.shape = AdapterTexture(impl, emitter.texture);
        c.blend = {emitter.blend == Scene::ParticleBlend::Additive ? 1.0f : 0.0f,
                   draw.shape.IsValid() ? 1.0f : 0.0f,
                   0.0f,
                   0.0f};
        c.cameraRight = right;
        c.cameraUp = up;
        draw.distanceSq = candidate->distanceSq;
        particles.draws.push_back(draw);
    }
    if (particles.draws.empty())
        return;

    auto& graph = impl.frameGraph;
    graph.Clear();
    const auto state = graph.ImportTexture("ParticleState", particles.state);
    bool ran = false;
    graph.AddPass("ParticleUpdate",
                  {},
                  {{state, RG::RGAccess::Write}},
                  [&particles, &ran](RG::RGPassContext& context) {
                      auto& commands = context.Commands();
                      if (!commands.BeginComputePass())
                          return;
                      bool ok = commands.SetPipeline(particles.updatePipeline) &&
                                commands.SetBindingSet(particles.updateSet);
                      for (const auto& draw : particles.draws)
                      {
                          const auto slots = static_cast<std::uint32_t>(draw.constants.timing.y);
                          ok = ok && commands.SetConstants(kUpdateConstantsSlot, draw.constants) &&
                               commands.Dispatch((slots + kThreads - 1u) / kThreads, 1u, 1u);
                      }
                      ran = commands.EndComputePass() && ok;
                  });
    if (graph.Compile())
    {
        RG::RGFrameExecutionDesc desc{};
        desc.frameAlreadyOpen = true;
        (void)impl.graphExecutor.Execute(graph, *impl.graphics, desc);
    }
    // The pass reads this function's locals; nothing may run it later.
    graph.Clear();
    if (!ran)
    {
        LOG_CAT_ERROR(Render, "Submit: particle update did not run");
        particles.draws.clear();
        particles.allocations.clear();
        return;
    }
    ++diag.particleUpdatePassExecuted;
    // Drawn farthest first, so nearer smoke covers farther.
    std::stable_sort(particles.draws.begin(),
                     particles.draws.end(),
                     [](const ParticleResources::Draw& a, const ParticleResources::Draw& b) {
                         return a.distanceSq > b.distanceSq;
                     });
}

void RecordParticleDraws(Impl& impl,
                         Gfx::GraphicsCommandList& commands,
                         const SceneTarget& target,
                         const GpuFrameConstants& frame)
{
    auto& particles = impl.particles;
    if (particles.draws.empty() || !particles.ready)
        return;
    auto& diag = impl.currentFrameDiagnostics;
    Gfx::PipelineHandle lastPipeline{};
    Gfx::BindingSetHandle lastSet{};
    for (const auto& draw : particles.draws)
    {
        const auto pipeline = PipelineFor(impl, target, draw.constants.blend.x > 0.5f);
        const auto set = SetFor(impl, draw.shape);
        if (!pipeline.IsValid() || !set.IsValid())
            continue;
        const bool newPipeline = !Same(pipeline, lastPipeline);
        if (newPipeline && !commands.SetPipeline(pipeline))
            return;
        // A new pipeline or binding set starts its constants afresh.
        bool ok = (!newPipeline && Same(set, lastSet)) ||
                  (commands.SetBindingSet(set) && commands.SetConstants(kFrameSlot, frame));
        lastPipeline = pipeline;
        const auto slots = static_cast<std::uint32_t>(draw.constants.timing.y);
        ok = ok && commands.SetConstants(kEmitterSlot, draw.constants) &&
             commands.Draw({6u, slots, 0u, 0u});
        if (!ok)
            return;
        lastSet = set;
        ++diag.particleEmittersDrawn;
        ++diag.particleDrawCalls;
        diag.particleSlotsDrawn += slots;
    }
}

void ForgetParticleTexture(Impl& impl, Gfx::TextureHandle texture) noexcept
{
    std::erase_if(impl.particles.sets, [&](const ParticleResources::DrawSet& entry) {
        const bool reads = Same(entry.shape, texture);
        if (reads && impl.graphics && entry.set.IsValid())
            impl.graphics->DestroyBindingSet(entry.set);
        return reads;
    });
}

void DestroyParticleResources(Impl& impl) noexcept
{
    auto& particles = impl.particles;
    DestroySets(impl);
    if (impl.graphics)
    {
        auto& gfx = *impl.graphics;
        for (const auto& entry : particles.pipelines)
        {
            if (entry.handle.IsValid())
                gfx.DestroyPipeline(entry.handle);
        }
        if (particles.updatePipeline.IsValid())
            gfx.DestroyPipeline(particles.updatePipeline);
        for (const auto layout : {particles.updateLayout, particles.drawLayout})
        {
            if (layout.IsValid())
                gfx.DestroyBindingLayout(layout);
        }
        for (const auto shader : {particles.updateCS, particles.drawVS, particles.drawPS})
        {
            if (shader.IsValid())
                gfx.DestroyShader(shader);
        }
        if (particles.sampler.IsValid())
            gfx.DestroySampler(particles.sampler);
        if (particles.state.IsValid())
            gfx.DestroyTexture(particles.state);
    }
    particles = {};
}

} // namespace SagaEngine::Render::Backend
