// SPDX-License-Identifier: MPL-2.0
/// @file DiligentIrradianceVolume.cpp
/// @brief The irradiance volume: a grid of probes across a box. Each probe
///        draws the scene around it into six small faces with the scene
///        passes, lit by the sun (in a shadow fitted over the box), the
///        local lights and the sky; a compute pass turns the faces into
///        first-order spherical harmonics in three volume textures. The
///        probes are drawn a few each frame into one set of textures while
///        the scene reads the other, and the sets swap when all are done.

#include "SagaEngine/Render/Backend/Diligent/DiligentIrradianceVolume.h"

#include "SagaEngine/Core/Profiling/ProfilerMacros.h"
#include "SagaEngine/Render/Backend/Diligent/DiligentReflectionProbe.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <string>
#include <vector>

#include "DiligentIrradianceVolumeShaders.inl"

namespace SagaEngine::Render::Backend
{

namespace
{

using ::SagaEngine::Math::Mat4;
using ::SagaEngine::Math::Vec3;

constexpr std::uint32_t kFaces = 6u;
/// Texels a side of each probe's face: irradiance needs little detail.
constexpr std::uint32_t kFaceSize = 16u;
/// Probes drawn in one go: their faces share one texture array, which
/// holds at most 64 layers.
constexpr std::uint32_t kProbesPerBatch = Gfx::kMaxGraphicsTextureArrayLayers / kFaces;
constexpr std::uint32_t kConstantsSlot = 0u;
constexpr std::uint32_t kFacesSlot = 1u;
constexpr std::uint32_t kFirstChannelSlot = 2u;
/// How far the sun's shadow over the box reaches past it, as a share of
/// the box, so the probes near its sides see shaded ground beyond it too.
constexpr float kShadowMargin = 0.5f;
/// How far a lookup moves off the surface, as a share of the probes'
/// spacing.
constexpr float kLookupOffset = 0.25f;

/// Mirrors cbuffer SagaConstants0 of the project shader.
struct ProjectConstants
{
    std::array<std::uint32_t, 4> batch{}; ///< first probe, probes, face size
    std::array<std::uint32_t, 4> cells{};
};

/// A compute slot of the project layout; its stable id follows the slot.
[[nodiscard]] Gfx::GraphicsBindingLayoutSlot Slot(std::uint32_t slot,
                                                  Gfx::GraphicsBindingType type,
                                                  std::uint32_t constantBytes = 0u)
{
    Gfx::GraphicsBindingLayoutSlot entry{};
    entry.stableId = (entry.slot = slot) + 1u;
    entry.type = type;
    entry.constantBytes = constantBytes;
    entry.frequency = Gfx::GraphicsBindingFrequency::Pass;
    entry.stages = Gfx::kGraphicsShaderStageCompute;
    return entry;
}

/// Binds `texture` at `slot` of `desc`.
void AddTexture(Gfx::GraphicsBindingSetDesc& desc, std::uint32_t slot, Gfx::TextureHandle texture)
{
    auto& ref = desc.resources.emplace_back();
    ref.stableId = (ref.slot = slot) + 1u;
    ref.handle = texture;
    ref.kind = Gfx::GraphicsResourceKind::Texture;
}

[[nodiscard]] bool EnsureShared(DiligentBackendState& impl)
{
    auto& volume = impl.irradiance;
    if (volume.sharedReady)
        return true;
    if (volume.sharedFailed || !impl.graphics)
        return false;
    auto& gfx = *impl.graphics;

    Gfx::ShaderDesc shader{};
    shader.debugName = "IrradianceProject.cs";
    shader.sourceIdentity = "SagaEngine/Render/IrradianceProject.cs";
    shader.stage = Gfx::ShaderStage::Compute;
    shader.source = IrradianceVolumeShaders::kProjectCS;
    volume.shader = gfx.CreateShader(shader);

    using Type = Gfx::GraphicsBindingType;
    Gfx::GraphicsBindingLayoutDesc layout{};
    layout.debugName = "IrradianceProjectLayout";
    layout.slots.push_back(Slot(kConstantsSlot, Type::InlineConstants, sizeof(ProjectConstants)));
    layout.slots.push_back(Slot(kFacesSlot, Type::SampledTexture));
    for (std::uint32_t channel = 0; channel < 3u; ++channel)
        layout.slots.push_back(Slot(kFirstChannelSlot + channel, Type::StorageTexture));
    volume.layout = gfx.CreateBindingLayout(layout);
    if (volume.shader.IsValid() && volume.layout.IsValid())
        volume.pipeline = gfx.CreatePipeline(
            Gfx::MakeComputePipelineDesc("IrradianceProject", volume.shader, volume.layout));

    volume.sharedReady = volume.pipeline.IsValid();
    if (!volume.sharedReady)
    {
        LOG_CAT_ERROR(Render, "Irradiance volume: failed to create its shader or pipeline");
        volume.sharedFailed = true;
    }
    return volume.sharedReady;
}

void DestroySet(DiligentBackendState& impl, IrradianceVolumeResources::Set& set) noexcept
{
    if (impl.graphics)
    {
        if (set.inputs.IsValid())
            impl.graphics->DestroyBindingSet(set.inputs);
        for (const auto texture : set.channels)
        {
            if (texture.IsValid())
                impl.graphics->DestroyTexture(texture);
        }
    }
    set = {};
}

void DestroyFaces(DiligentBackendState& impl) noexcept
{
    auto& volume = impl.irradiance;
    if (impl.graphics)
    {
        for (const auto texture : {volume.faces, volume.depth})
        {
            if (texture.IsValid())
                impl.graphics->DestroyTexture(texture);
        }
    }
    volume.faces = {};
    volume.depth = {};
    volume.faceLayers = 0;
}

/// The faces of `probes` probes and the depth they are drawn with.
[[nodiscard]] bool EnsureFaces(DiligentBackendState& impl, std::uint32_t probes)
{
    auto& volume = impl.irradiance;
    if (volume.faces.IsValid() && volume.faceLayers == probes * kFaces)
        return true;
    // The sets read the old faces.
    for (auto& set : volume.sets)
    {
        if (set.inputs.IsValid())
            impl.graphics->DestroyBindingSet(set.inputs);
        set.inputs = {};
    }
    DestroyFaces(impl);

    Gfx::TextureDesc faces{};
    faces.debugName = "IrradianceProbeFaces";
    faces.width = kFaceSize;
    faces.height = kFaceSize;
    faces.arrayLayers = static_cast<std::uint16_t>(probes * kFaces);
    faces.dimension = Gfx::TextureDimension::Texture2DArray;
    faces.format = Gfx::ResourceFormat::Rgba16Float;
    faces.usage = Gfx::TextureUsageFlags::RenderTarget | Gfx::TextureUsageFlags::Sampled;
    volume.faces = impl.graphics->CreateTexture(faces);
    Gfx::TextureDesc depth{};
    depth.debugName = "IrradianceProbeDepth";
    depth.width = kFaceSize;
    depth.height = kFaceSize;
    depth.format = Gfx::ResourceFormat::Depth32Float;
    depth.usage = Gfx::TextureUsageFlags::DepthStencil;
    volume.depth = impl.graphics->CreateTexture(depth);
    if (!volume.faces.IsValid() || !volume.depth.IsValid())
    {
        LOG_CAT_ERROR(Render, "Irradiance volume: failed to create the probes' faces");
        DestroyFaces(impl);
        return false;
    }
    volume.faceLayers = probes * kFaces;
    return true;
}

/// Set `index` with `cells` probes and the binding set that fills it.
[[nodiscard]] bool EnsureSet(DiligentBackendState& impl,
                             int index,
                             const std::array<std::uint32_t, 3>& cells)
{
    auto& volume = impl.irradiance;
    auto& set = volume.sets[static_cast<std::size_t>(index)];
    if (set.cells != cells)
    {
        DestroySet(impl, set);
        static constexpr std::array<const char*, 3> kNames{"IrradianceRed",
                                                           "IrradianceGreen",
                                                           "IrradianceBlue"};
        for (std::uint32_t channel = 0; channel < 3u; ++channel)
        {
            Gfx::TextureDesc desc{};
            desc.debugName = kNames[channel];
            desc.width = cells[0];
            desc.height = cells[1];
            desc.depth = cells[2];
            desc.dimension = Gfx::TextureDimension::Texture3D;
            desc.format = Gfx::ResourceFormat::Rgba16Float;
            desc.usage = Gfx::TextureUsageFlags::Storage | Gfx::TextureUsageFlags::Sampled;
            set.channels[channel] = impl.graphics->CreateTexture(desc);
            if (!set.channels[channel].IsValid())
            {
                LOG_CAT_ERROR(Render, "Irradiance volume: failed to create its textures");
                DestroySet(impl, set);
                return false;
            }
        }
        set.cells = cells;
    }
    if (!set.inputs.IsValid())
    {
        Gfx::GraphicsBindingSetDesc desc{};
        desc.debugName = "IrradianceProjectInputs";
        desc.layout = volume.layout;
        AddTexture(desc, kFacesSlot, volume.faces);
        for (std::uint32_t channel = 0; channel < 3u; ++channel)
            AddTexture(desc, kFirstChannelSlot + channel, set.channels[channel]);
        set.inputs = impl.graphics->CreateBindingSet(desc);
    }
    return set.inputs.IsValid();
}

/// Probes along each side of `volume`'s box: `probes` along the longest,
/// the others about as far apart, two at least.
[[nodiscard]] std::array<std::uint32_t, 3> CellsFor(const Scene::IrradianceVolumeData& volume,
                                                    std::uint32_t probes) noexcept
{
    const std::array<float, 3> extent{std::max(volume.boxMax.x - volume.boxMin.x, 0.0f),
                                      std::max(volume.boxMax.y - volume.boxMin.y, 0.0f),
                                      std::max(volume.boxMax.z - volume.boxMin.z, 0.0f)};
    const float longest = std::max({extent[0], extent[1], extent[2], 1e-4f});
    std::array<std::uint32_t, 3> cells{};
    for (std::size_t axis = 0; axis < 3u; ++axis)
    {
        const float share = extent[axis] / longest * static_cast<float>(probes - 1u);
        cells[axis] = std::clamp(static_cast<std::uint32_t>(std::lround(share)) + 1u, 2u, probes);
    }
    return cells;
}

[[nodiscard]] std::uint64_t Mix(std::uint64_t hash, const void* data, std::size_t bytes) noexcept
{
    const auto* p = static_cast<const unsigned char*>(data);
    for (std::size_t i = 0; i < bytes; ++i)
    {
        hash ^= p[i];
        hash *= 1099511628211ull;
    }
    return hash;
}

/// What lights the probes: the sky, the sun and every local light.
[[nodiscard]] std::uint64_t LightKey(const EnvironmentConstants& sky,
                                     const Scene::RenderLightingData& lighting) noexcept
{
    std::uint64_t hash = 14695981039346656037ull;
    hash = Mix(hash, &sky, sizeof(sky));
    const auto& sun = lighting.directional;
    const float sunValues[] = {lighting.directionalEnabled ? 1.0f : 0.0f,
                               sun.direction.x,
                               sun.direction.y,
                               sun.direction.z,
                               sun.color.x,
                               sun.color.y,
                               sun.color.z,
                               sun.intensity,
                               lighting.ambient.color.x,
                               lighting.ambient.color.y,
                               lighting.ambient.color.z,
                               lighting.ambient.intensity};
    hash = Mix(hash, sunValues, sizeof(sunValues));
    for (const auto& light : lighting.localLights)
    {
        const float values[] = {static_cast<float>(light.type),
                                light.position.x,
                                light.position.y,
                                light.position.z,
                                light.direction.x,
                                light.direction.y,
                                light.direction.z,
                                light.color.x,
                                light.color.y,
                                light.color.z,
                                light.intensity,
                                light.range,
                                light.innerConeCos,
                                light.outerConeCos,
                                light.castsShadows ? 1.0f : 0.0f};
        hash = Mix(hash, values, sizeof(values));
    }
    return hash;
}

[[nodiscard]] Vec3 ProbePosition(const Scene::IrradianceVolumeData& volume,
                                 const std::array<std::uint32_t, 3>& cells,
                                 std::uint32_t index) noexcept
{
    const std::uint32_t x = index % cells[0];
    const std::uint32_t y = (index / cells[0]) % cells[1];
    const std::uint32_t z = index / (cells[0] * cells[1]);
    const auto at = [](float low, float high, std::uint32_t i, std::uint32_t n) {
        return low + (high - low) * static_cast<float>(i) / static_cast<float>(n - 1u);
    };
    return {at(volume.boxMin.x, volume.boxMax.x, x, cells[0]),
            at(volume.boxMin.y, volume.boxMax.y, y, cells[1]),
            at(volume.boxMin.z, volume.boxMax.z, z, cells[2])};
}

/// An orthographic sun shadow over the box and a margin around it, drawn
/// into the first layer of the shadow map before the frame's own cascades
/// overwrite it. Fills `cascades` with it as the only cascade.
[[nodiscard]] bool DrawSunShadowOverBox(DiligentBackendState& impl,
                                        const DrawList& list,
                                        const Scene::IrradianceVolumeData& volume,
                                        const Vec3& sunDirection,
                                        ShadowCascades& cascades)
{
    const Vec3 center = (volume.boxMin + volume.boxMax) * 0.5f;
    const Vec3 half = (volume.boxMax - volume.boxMin) * (0.5f * (1.0f + 2.0f * kShadowMargin));
    const float radius = std::max(half.Length(), 0.5f);
    const Vec3 up = std::abs(sunDirection.y) < 0.99f ? Vec3{0.0f, 1.0f, 0.0f}
                                                     : Vec3{0.0f, 0.0f, 1.0f};
    const auto view = Mat4::LookAtRH(center - sunDirection * (2.0f * radius), center, up);
    const auto projection = Mat4::OrthoRH_ZO(-radius, radius, -radius, radius, 0.0f, 4.0f * radius);
    const auto viewProj = projection * view;

    std::vector<ShadowView> views{{viewProj, 0u}};
    if (!DrawShadowViews(impl,
                         list,
                         impl.shadow.texture,
                         impl.shadow.width,
                         views,
                         false,
                         "IrradianceShadow",
                         impl.currentFrameDiagnostics.irradianceShadowDrawCalls))
        return false;
    cascades = {};
    cascades.count = 1u;
    cascades.viewProj[0] = viewProj;
    cascades.metrics[0].texelWorldSize = 2.0f * radius / static_cast<float>(impl.shadow.width);
    cascades.metrics[0].depthRange = 4.0f * radius;
    cascades.splits[0] = 1.0e9f;
    return true;
}

/// Draws probes [first, first + count) of the wanted volume into the faces,
/// then turns them into set `index`'s texels, as a render graph of its own.
[[nodiscard]] bool DrawProbes(DiligentBackendState& impl,
                              const DrawList& list,
                              const Scene::RenderView& view,
                              const Scene::RenderLightingData& lighting,
                              const ShadowCascades& cascades,
                              int index,
                              std::uint32_t first,
                              std::uint32_t count)
{
    auto& volume = impl.irradiance;
    const auto& wanted = volume.wanted;
    FrameSetup setup{};
    setup.hdr = true;
    setup.cascades = cascades;
    std::vector<GpuFrameConstants> frames(count * kFaces);
    for (std::uint32_t probe = 0; probe < count; ++probe)
    {
        const ProbeCaptureView capture{ProbePosition(wanted.volume, wanted.cells, first + probe),
                                       0.05f,
                                       1000.0f};
        for (std::uint16_t face = 0; face < kFaces; ++face)
        {
            auto camera = ProbeFaceCamera(capture, face);
            frames[probe * kFaces + face] = BuildFrameConstants(
                impl, camera, lighting, view.environment, setup);
        }
    }

    const bool shadowActive = cascades.count > 0u;
    const SceneTarget target{
        Gfx::ResourceFormat::Rgba16Float, Gfx::ResourceFormat::Depth32Float, true, true};
    const auto& set = volume.sets[static_cast<std::size_t>(index)];
    ProjectConstants constants{};
    constants.batch = {first, count, kFaceSize, 0u};
    constants.cells = {wanted.cells[0], wanted.cells[1], wanted.cells[2], 0u};

    auto& graph = impl.frameGraph;
    graph.Clear();
    const auto faces = graph.ImportTexture("IrradianceProbeFaces", volume.faces);
    const auto depth = graph.ImportTexture("IrradianceProbeDepth", volume.depth);
    std::array<RG::RGResourceId, 3> channels{};
    for (std::uint32_t channel = 0; channel < 3u; ++channel)
        channels[channel] = graph.ImportTexture("IrradianceVolume" + std::to_string(channel),
                                                set.channels[channel]);
    bool drew = false;
    graph.AddPass("IrradianceProbes",
                  {},
                  {{faces, RG::RGAccess::Write}, {depth, RG::RGAccess::Write}},
                  [&](RG::RGPassContext& context) {
                      auto& commands = context.Commands();
                      Gfx::GraphicsViewport viewport{};
                      viewport.width = static_cast<float>(kFaceSize);
                      viewport.height = static_cast<float>(kFaceSize);
                      for (std::uint32_t layer = 0; layer < count * kFaces; ++layer)
                      {
                          Gfx::GraphicsRenderPassDesc pass{};
                          pass.colorCount = 1u;
                          pass.colors[0].target = context.Texture(faces);
                          pass.colors[0].load = Gfx::GraphicsLoadOp::Clear;
                          pass.colors[0].clearColor = {0.0f, 0.0f, 0.0f, 1.0f};
                          pass.colors[0].arrayLayer = static_cast<std::uint16_t>(layer);
                          pass.depth.target = context.Texture(depth);
                          pass.depth.load = Gfx::GraphicsLoadOp::Clear;
                          pass.depth.clearDepth = 1.0f;
                          if (!commands.BeginRenderPass(pass) || !commands.SetViewport(viewport))
                              return;
                          RecordSceneDraws(
                              impl, commands, list.opaque, target, frames[layer], shadowActive);
                          if (view.environment.sky.enabled)
                              RecordSky(impl, commands, target, frames[layer]);
                          if (!commands.EndRenderPass())
                              return;
                      }
                      drew = true;
                  });
    bool projected = false;
    graph.AddPass("IrradianceProject",
                  {{faces, RG::RGAccess::Read}},
                  {{channels[0], RG::RGAccess::Write},
                   {channels[1], RG::RGAccess::Write},
                   {channels[2], RG::RGAccess::Write}},
                  [&](RG::RGPassContext& context) {
                      auto& commands = context.Commands();
                      if (!commands.BeginComputePass())
                          return;
                      const bool ok = commands.SetPipeline(volume.pipeline) &&
                                      commands.SetBindingSet(set.inputs) &&
                                      commands.SetConstants(kConstantsSlot, constants) &&
                                      commands.Dispatch(count, 1u, 1u);
                      projected = commands.EndComputePass() && ok;
                  });
    bool submitted = false;
    if (graph.Compile())
    {
        RG::RGFrameExecutionDesc desc{};
        desc.frameAlreadyOpen = true;
        submitted = impl.graphExecutor.Execute(graph, *impl.graphics, desc).submitted;
    }
    // The passes read this function's locals; nothing may run them later.
    graph.Clear();
    return submitted && drew && projected;
}

} // namespace

void PrepareIrradianceVolume(DiligentBackendState& impl,
                             const Scene::RenderView& view,
                             const Scene::RenderLightingData& lighting)
{
    SAGA_PROFILE_BLOCK("Render::IrradianceVolume");
    auto& volume = impl.irradiance;
    volume.active = false;
    const auto& data = view.environment.irradiance;
    const auto& quality = impl.quality.applied.indirectLight;
    if (!data.enabled || !quality.enabled || !impl.graphics || !EnsureShared(impl))
        return;

    IrradianceVolumeKey key{};
    key.volume = data;
    key.cells = CellsFor(data, quality.probes);
    if (data.followsLight)
        key.light = LightKey(DescribeSky(view.environment, lighting), lighting);
    key.shadows = impl.shadow.texture.IsValid() && lighting.directionalEnabled &&
                  lighting.shadowsEnabled && impl.quality.applied.shadows.enabled;
    // Only the boxes, the cells, the revision and the light count.
    key.volume.blendDistance = 0.0f;
    key.volume.enabled = true;
    // A set being drawn is finished unless it is for another box: starting
    // over on every change would never show light that keeps changing. What
    // changed since is seen when the finished set is compared.
    const auto& wanted = volume.wanted;
    const bool drawable = key.volume.boxMin == wanted.volume.boxMin && key.volume.boxMax == wanted.volume.boxMax &&
                          key.cells == wanted.cells && key.shadows == wanted.shadows;
    if (!(volume.building ? drawable : (volume.front >= 0 && key == volume.shown)))
    {
        volume.wanted = key;
        volume.next = 0;
        volume.building = true;
    }

    // Only the first view of a frame draws probes.
    if (volume.building && !volume.drawnThisFrame)
    {
        volume.drawnThisFrame = true;
        const int back = volume.front == 0 ? 1 : 0;
        const auto& cells = volume.wanted.cells;
        const std::uint32_t total = cells[0] * cells[1] * cells[2];
        const std::uint32_t count = std::min(quality.probesPerFrame, total - volume.next);
        if (EnsureFaces(impl, std::min(quality.probesPerFrame, kProbesPerBatch)) &&
            EnsureSet(impl, back, cells) && PrepareSceneDraws(impl))
        {
            // The camera's counters stay its own.
            const RenderFrameDiagnostics before = impl.currentFrameDiagnostics;
            DrawList list = BuildDrawList(impl,
                                          ProbeFaceCamera(ProbeCaptureView{}, 0u),
                                          impl.environment.probe.items);
            ShadowCascades cascades{};
            if (volume.wanted.shadows &&
                !DrawSunShadowOverBox(
                    impl, list, volume.wanted.volume, lighting.directional.direction, cascades))
                cascades = {};
            const auto shadowCalls = impl.currentFrameDiagnostics.irradianceShadowDrawCalls;
            bool drew = true;
            for (std::uint32_t done = 0; drew && done < count; done += kProbesPerBatch)
                drew = DrawProbes(impl,
                                  list,
                                  view,
                                  lighting,
                                  cascades,
                                  back,
                                  volume.next + done,
                                  std::min(kProbesPerBatch, count - done));
            const auto calls = impl.currentFrameDiagnostics.mainPassDrawCalls -
                               before.mainPassDrawCalls;
            impl.currentFrameDiagnostics = before;
            auto& diag = impl.currentFrameDiagnostics;
            diag.irradianceShadowDrawCalls = shadowCalls;
            if (drew)
            {
                diag.irradianceProbesDrawn += count;
                diag.irradianceDrawCalls += calls;
                volume.next += count;
                if (volume.next >= total)
                {
                    volume.front = back;
                    volume.shown = volume.wanted;
                    volume.building = false;
                    ++diag.irradianceVolumeUpdates;
                }
            }
            else
            {
                LOG_CAT_ERROR(Render, "Irradiance volume: its probes could not be drawn");
            }
        }
    }
    volume.active = volume.front >= 0;
    if (volume.active)
        ++impl.currentFrameDiagnostics.irradianceVolumeRead;
}

void FillIrradianceConstants(const DiligentBackendState& impl,
                             const Scene::RenderView& view,
                             GpuFrameConstants& frame) noexcept
{
    const auto& volume = impl.irradiance;
    if (!volume.active)
        return;
    const auto& shown = volume.shown;
    const auto& box = shown.volume;
    frame.irradianceBoxMin = {box.boxMin.x, box.boxMin.y, box.boxMin.z, 1.0f};
    frame.irradianceBoxMax = {box.boxMax.x,
                              box.boxMax.y,
                              box.boxMax.z,
                              std::max(view.environment.irradiance.blendDistance, 0.0f)};
    const float spacing = std::min({(box.boxMax.x - box.boxMin.x) / float(shown.cells[0] - 1u),
                                    (box.boxMax.y - box.boxMin.y) / float(shown.cells[1] - 1u),
                                    (box.boxMax.z - box.boxMin.z) / float(shown.cells[2] - 1u)});
    frame.irradianceGrid = {static_cast<float>(shown.cells[0]),
                            static_cast<float>(shown.cells[1]),
                            static_cast<float>(shown.cells[2]),
                            std::max(spacing, 0.0f) * kLookupOffset};
}

std::array<Gfx::TextureHandle, 3> IrradianceVolumeInputs(const DiligentBackendState& impl) noexcept
{
    const auto& volume = impl.irradiance;
    if (volume.front >= 0)
        return volume.sets[static_cast<std::size_t>(volume.front)].channels;
    const auto fallback = impl.sceneDraws.volumetricFogFallback;
    return {fallback, fallback, fallback};
}

void DestroyIrradianceVolume(DiligentBackendState& impl, bool everything) noexcept
{
    auto& volume = impl.irradiance;
    for (auto& set : volume.sets)
        DestroySet(impl, set);
    DestroyFaces(impl);
    volume.front = -1;
    volume.building = false;
    volume.next = 0;
    volume.active = false;
    if (!everything)
        return;
    if (impl.graphics)
    {
        if (volume.pipeline.IsValid())
            impl.graphics->DestroyPipeline(volume.pipeline);
        if (volume.layout.IsValid())
            impl.graphics->DestroyBindingLayout(volume.layout);
        if (volume.shader.IsValid())
            impl.graphics->DestroyShader(volume.shader);
    }
    volume = {};
}

} // namespace SagaEngine::Render::Backend
