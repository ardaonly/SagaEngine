// SPDX-License-Identifier: MPL-2.0
/// @file DiligentReflectionProbe.cpp
/// @brief Draws the scene into the reflection probe's cube.
///
/// Each face is drawn with the scene passes into one face of the source
/// cube, in HDR, then the probe's maps are filtered from it the same way
/// the sky's are. The draws are counted apart from the camera's.

#include "SagaEngine/Render/Backend/Diligent/DiligentReflectionProbe.h"

#include "SagaEngine/Core/Profiling/ProfilerMacros.h"

#include <array>
#include <cstring>
#include <numbers>

namespace SagaEngine::Render::Backend
{

namespace
{

using ::SagaEngine::Math::Mat4;
using ::SagaEngine::Math::Vec3;

constexpr std::uint16_t kFaces = 6u;

struct FaceBasis
{
    Vec3 forward;
    Vec3 up;
};

/// Forward and screen up of each face, matching CubeDirection in the
/// environment shaders.
constexpr std::array<FaceBasis, kFaces> kFaceBases{{
    {{1.0f, 0.0f, 0.0f}, {0.0f, 1.0f, 0.0f}},
    {{-1.0f, 0.0f, 0.0f}, {0.0f, 1.0f, 0.0f}},
    {{0.0f, 1.0f, 0.0f}, {0.0f, 0.0f, -1.0f}},
    {{0.0f, -1.0f, 0.0f}, {0.0f, 0.0f, 1.0f}},
    {{0.0f, 0.0f, 1.0f}, {0.0f, 1.0f, 0.0f}},
    {{0.0f, 0.0f, -1.0f}, {0.0f, 1.0f, 0.0f}},
}};

/// A depth target as large as one face, made again on a new size.
[[nodiscard]] bool EnsureProbeDepth(DiligentBackendState& impl, std::uint32_t size)
{
    auto& probe = impl.environment.probe;
    if (probe.depth.IsValid() && probe.depthSize == size)
        return true;
    if (probe.depth.IsValid())
        impl.graphics->DestroyTexture(probe.depth);

    Gfx::TextureDesc desc{};
    desc.debugName = "ReflectionProbeDepth";
    desc.width = size;
    desc.height = size;
    desc.format = Gfx::ResourceFormat::Depth32Float;
    desc.usage = Gfx::TextureUsageFlags::DepthStencil;
    probe.depth = impl.graphics->CreateTexture(desc);
    probe.depthSize = probe.depth.IsValid() ? size : 0u;
    return probe.depth.IsValid();
}

} // namespace

Scene::Camera ProbeFaceCamera(const ProbeCaptureView& view, std::uint16_t face)
{
    const auto& basis = kFaceBases[face % kFaces];
    Scene::Camera camera{};
    camera.position = view.position;
    camera.view = Mat4::LookAtRH(view.position, view.position + basis.forward, basis.up);
    // The face's u runs the other way from the view's right, so x is
    // mirrored after projection.
    camera.projection = Mat4::FromScale({-1.0f, 1.0f, 1.0f}) *
                        Mat4::PerspectiveRH_ZO(std::numbers::pi_v<float> * 0.5f,
                                               1.0f,
                                               view.nearDistance,
                                               view.farDistance);
    camera.RecomputeViewProj();
    return camera;
}

namespace
{

/// Draws `records` and the sky into every face of the probe's source
/// cube, lit by the sky's maps and without shadows, as a render graph of its
/// own, then filters the probe's maps from it.
[[nodiscard]] bool CaptureReflectionProbe(DiligentBackendState& impl,
                                          const std::vector<DrawRecord>& records,
                                          const ProbeCaptureView& view,
                                          const Scene::RenderLightingData& lighting,
                                          const Scene::RenderEnvironmentData& env)
{
    SAGA_PROFILE_BLOCK("Render::ReflectionProbe");
    auto& probe = impl.environment.probe;
    if (!EnsureProbeDepth(impl, probe.maps.size) || !PrepareSceneDraws(impl))
        return false;

    FrameSetup setup{};
    setup.hdr = true;
    std::array<GpuFrameConstants, kFaces> frames{};
    for (std::uint16_t face = 0; face < kFaces; ++face)
        frames[face] =
            BuildFrameConstants(impl, ProbeFaceCamera(view, face), lighting, env, setup);

    const SceneTarget target{
        Gfx::ResourceFormat::Rgba16Float, Gfx::ResourceFormat::Depth32Float, true, true};
    const auto size = probe.maps.size;
    auto& graph = impl.frameGraph;
    graph.Clear();
    const auto source = graph.ImportTexture("ReflectionProbeSource", probe.maps.source);
    const auto depth = graph.ImportTexture("ReflectionProbeDepth", probe.depth);
    graph.AddPass("ReflectionProbe",
                  {},
                  {{source, RG::RGAccess::Write}, {depth, RG::RGAccess::Write}},
                  [&](RG::RGPassContext& context) {
                      auto& commands = context.Commands();
                      Gfx::GraphicsViewport viewport{};
                      viewport.width = static_cast<float>(size);
                      viewport.height = static_cast<float>(size);
                      for (std::uint16_t face = 0; face < kFaces; ++face)
                      {
                          Gfx::GraphicsRenderPassDesc pass{};
                          pass.colorCount = 1u;
                          pass.colors[0].target = context.Texture(source);
                          pass.colors[0].load = Gfx::GraphicsLoadOp::Clear;
                          pass.colors[0].clearColor = {0.0f, 0.0f, 0.0f, 1.0f};
                          pass.colors[0].arrayLayer = face;
                          pass.depth.target = context.Texture(depth);
                          pass.depth.load = Gfx::GraphicsLoadOp::Clear;
                          pass.depth.clearDepth = 1.0f;
                          if (!commands.BeginRenderPass(pass) || !commands.SetViewport(viewport))
                              return;
                          RecordSceneDraws(impl, commands, records, target, frames[face], false);
                          if (env.sky.enabled)
                              RecordSky(impl, commands, target, frames[face]);
                          if (!commands.EndRenderPass())
                              return;
                      }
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
    if (!submitted)
    {
        LOG_CAT_ERROR(Render, "ReflectionProbe: the probe's graph was not submitted");
        return false;
    }
    if (!FilterEnvironment(impl, probe.maps))
    {
        LOG_CAT_ERROR(Render, "ReflectionProbe: filtering the probe's cube failed");
        return false;
    }
    return true;
}

} // namespace

bool PrepareReflectionProbe(DiligentBackendState& impl,
                            const Scene::RenderView& view,
                            const Scene::RenderLightingData& lighting)
{
    auto& probe = impl.environment.probe;
    probe.active = false;
    if (!view.probeDrawItems.empty())
    {
        // Bone palettes live for one frame only, so moving characters are
        // left to the camera.
        probe.items.clear();
        probe.surfaces.clear();
        // Never grown below, so the items may point into it.
        probe.surfaces.reserve(view.probeDrawItems.size());
        for (const auto& item : view.probeDrawItems)
        {
            if (item.boneMatrices != nullptr && item.boneCount != 0)
                continue;
            probe.items.push_back(item);
            // The view's own surface is gone once Submit returns.
            if (item.surface != nullptr)
                probe.items.back().surface = &probe.surfaces.emplace_back(*item.surface);
        }
    }

    const auto& data = view.environment.probe;
    const auto& quality = impl.quality.applied.reflections;
    if (!data.enabled || !quality.probe || quality.environmentSize == 0u || !impl.graphics)
        return false;
    if (probe.maps.size != quality.environmentSize)
        probe.filled = false;
    if (!EnsureFilteredEnvironment(impl, probe.maps, quality.environmentSize, "ReflectionProbe"))
        return false;

    const EnvironmentConstants sky = DescribeSky(view.environment, lighting);
    const auto& drawn = probe.drawn;
    const bool same = probe.filled && drawn.revision == data.revision &&
                      drawn.position == data.position && drawn.boxMin == data.boxMin &&
                      drawn.boxMax == data.boxMax &&
                      (!data.followsLight || std::memcmp(&sky, &probe.drawnSky, sizeof(sky)) == 0);
    if (!same)
    {
        // The camera's counters stay its own; the probe's draws are counted
        // on their own line.
        const RenderFrameDiagnostics before = impl.currentFrameDiagnostics;
        const ProbeCaptureView capture{data.position};
        DrawList list = BuildDrawList(impl, ProbeFaceCamera(capture, 0u), probe.items);
        const bool drew =
            CaptureReflectionProbe(impl, list.opaque, capture, lighting, view.environment);
        const auto calls = impl.currentFrameDiagnostics.mainPassDrawCalls -
                           before.mainPassDrawCalls;
        impl.currentFrameDiagnostics = before;
        if (!drew)
        {
            probe.filled = false;
            return true;
        }
        impl.currentFrameDiagnostics.reflectionProbeDrawCalls += calls;
        ++impl.currentFrameDiagnostics.reflectionProbeUpdates;
        probe.drawn = data;
        probe.drawnSky = sky;
        probe.filled = true;
    }
    // Blending and box are read every frame, so they may change freely.
    probe.drawn.blendDistance = data.blendDistance;
    probe.active = true;
    return !same;
}

} // namespace SagaEngine::Render::Backend
