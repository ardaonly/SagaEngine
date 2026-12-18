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
    if (probe.dsv && probe.depthSize == size)
        return true;
    if (probe.depth.IsValid())
        impl.graphics->DestroyTexture(probe.depth);
    probe.dsv = nullptr;

    Gfx::TextureDesc desc{};
    desc.debugName = "ReflectionProbeDepth";
    desc.width = size;
    desc.height = size;
    desc.format = Gfx::ResourceFormat::Depth32Float;
    desc.usage = Gfx::TextureUsageFlags::DepthStencil;
    probe.depth = impl.graphics->CreateTexture(desc);
    auto* depth = impl.graphics->ResolveNativeTexture(probe.depth);
    probe.dsv = depth ? depth->GetDefaultView(Diligent::TEXTURE_VIEW_DEPTH_STENCIL) : nullptr;
    probe.depthSize = probe.dsv ? size : 0u;
    return probe.dsv != nullptr;
}

/// Draws one face of the source cube.
void DrawFace(DiligentBackendState& impl,
              Diligent::IDeviceContext* ctx,
              std::vector<DrawRecord>& records,
              const ProbeCaptureView& view,
              const Scene::RenderLightingData& lighting,
              const Scene::RenderEnvironmentData& env,
              std::uint64_t frameSerial,
              std::uint16_t face)
{
    auto& probe = impl.environment.probe;
    auto* rtv = impl.graphics->ResolveNativeTextureTarget(probe.maps.source, 0u, face);
    if (!rtv)
        return;
    ctx->SetRenderTargets(1, &rtv, probe.dsv, Diligent::RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
    constexpr float kBlack[4] = {0.0f, 0.0f, 0.0f, 1.0f};
    ctx->ClearRenderTarget(rtv, kBlack, Diligent::RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
    ctx->ClearDepthStencil(probe.dsv,
                           Diligent::CLEAR_DEPTH_FLAG,
                           1.0f,
                           0,
                           Diligent::RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
    ctx->SetViewports(1, nullptr, 0, 0);
    ctx->SetScissorRects(0, nullptr, 0, 0);

    FrameSetup setup{};
    setup.hdr = true;
    WriteFrameConstants(impl, ctx, ProbeFaceCamera(view, face), lighting, env, setup);

    const SceneTarget target{impl.hdrTarget.colorFormat, impl.hdrTarget.depthFormat, true, true};
    DrawSceneRecords(impl, ctx, records, target, false, frameSerial);
    if (env.sky.enabled)
        RenderSky(impl, ctx, target);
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
/// cube, lit by the sky's maps and without shadows, then filters the
/// probe's maps from it.
[[nodiscard]] bool CaptureReflectionProbe(DiligentBackendState& impl,
                                          Diligent::IDeviceContext* ctx,
                                          std::vector<DrawRecord>& records,
                                          const ProbeCaptureView& view,
                                          const Scene::RenderLightingData& lighting,
                                          const Scene::RenderEnvironmentData& env,
                                          std::uint64_t frameSerial)
{
    SAGA_PROFILE_BLOCK("Render::ReflectionProbe");
    if (!EnsureProbeDepth(impl, impl.environment.probe.maps.size))
        return false;
    {
        const GpuPassTiming timing(impl, "ReflectionProbe");
        for (std::uint16_t face = 0; face < kFaces; ++face)
            DrawFace(impl, ctx, records, view, lighting, env, frameSerial, face);
    }
    ctx->SetRenderTargets(0, nullptr, nullptr, Diligent::RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
    if (!FilterEnvironment(impl, impl.environment.probe.maps))
    {
        LOG_CAT_ERROR(Render, "ReflectionProbe: filtering the probe's cube failed");
        return false;
    }
    return true;
}

} // namespace

bool PrepareReflectionProbe(DiligentBackendState& impl,
                            Diligent::IDeviceContext* ctx,
                            const Scene::RenderView& view,
                            const Scene::RenderLightingData& lighting,
                            std::uint64_t frameSerial)
{
    auto& probe = impl.environment.probe;
    probe.active = false;
    if (!view.probeDrawItems.empty())
    {
        // Bone palettes live for one frame only, so moving characters are
        // left to the camera.
        probe.items.clear();
        for (const auto& item : view.probeDrawItems)
        {
            if (item.boneMatrices == nullptr || item.boneCount == 0)
                probe.items.push_back(item);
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
                      std::memcmp(&sky, &probe.drawnSky, sizeof(sky)) == 0;
    if (!same)
    {
        // The camera's counters stay its own; the probe's draws are counted
        // on their own line.
        const RenderFrameDiagnostics before = impl.currentFrameDiagnostics;
        const ProbeCaptureView capture{data.position};
        DrawList list = BuildDrawList(impl, ProbeFaceCamera(capture, 0u), probe.items);
        const bool drew = CaptureReflectionProbe(
            impl, ctx, list.opaque, capture, lighting, view.environment, frameSerial);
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
