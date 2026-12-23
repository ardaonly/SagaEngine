// SPDX-License-Identifier: MPL-2.0
/// @file DiligentRenderBackendSubmit.cpp
/// @brief Scene submission: shadow pass, main pass, sky and tone mapping.
///
/// Submit() runs these steps in order; each is its own function so a new
/// pass (bloom, FXAA, cascades) is added as one more step, not by growing
/// one loop:
///   1. BuildDrawList       — resolve handles, reject invalid items, order draws;
///                            CullDrawListToView keeps what the camera sees.
///   2. BuildFrameConstants — camera, lights, environment (once per Submit).
///   3. RenderShadowGraph   — directional shadow map, fitted to the camera,
///                            as a render graph of its own.
///   4. RenderSceneGraph    — opaque, sky, transparent into the view target
///                            (only the draws in view),
///                            as the next render graph; with ambient
///                            occlusion, the opaque depth and GTAO first.
///   5. RenderFrameGraph    — the last render graph: tone mapping from the
///                            HDR target to the back buffer (only when HDR
///                            is on).
/// World debug draws still use the device context, between 4 and 5.
///
/// The quality settings (impl.quality.applied) decide whether the shadow
/// pass runs, the map size, its reach, the filter width, the size of the
/// HDR target relative to the back buffer and whether GTAO runs.

#include "SagaEngine/Core/Profiling/ProfilerMacros.h"
#include "SagaEngine/Render/Backend/DebugFont.h"
#include "SagaEngine/Render/Backend/Diligent/DiligentIrradianceVolume.h"
#include "SagaEngine/Render/Backend/Diligent/DiligentReflectionProbe.h"
#include "SagaEngine/Render/Backend/Diligent/DiligentScenePasses.h"

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace SagaEngine::Render::Backend
{

namespace
{

using Impl = DiligentBackendState;

void Store(GpuFloat4x4& dst, const ::SagaEngine::Math::Mat4& src) noexcept
{
    std::copy(src.Data(), src.Data() + 16, dst.m);
}

/// Runs tone mapping and SMAA on the render graph, after the scene graph and
/// the world debug draws.
void RenderFrameGraph(Impl& impl, const Scene::PostProcessData& post, float frameSeconds)
{
    auto& graph = impl.frameGraph;
    graph.Clear();
    if (!AddPostProcessPasses(impl, post, frameSeconds))
        return;
    if (!graph.Compile())
    {
        LOG_CAT_ERROR(Render, "Submit: frame graph did not compile");
        return;
    }

    RG::RGFrameExecutionDesc desc{};
    desc.frameAlreadyOpen = true;
    const auto result = impl.graphExecutor.Execute(graph, *impl.graphics, desc);
    if (!result.submitted)
    {
        LOG_CAT_ERROR(Render, "Submit: frame graph was not submitted");
        return;
    }
    ++impl.currentFrameDiagnostics.toneMapPassExecuted;
}

} // anonymous namespace

void DiligentRenderBackend::Submit(const Scene::Camera&     camera,
                                   const Scene::RenderView& view)
{
    SAGA_PROFILE_BLOCK("Render::Submit");
    if (!m_Impl->runtime->IsInitialized() || !m_Impl->runtime->Context() ||
        !m_Impl->runtime->SwapChain() || !m_Impl->graphics)
    {
        return;
    }

    auto& impl = *m_Impl;
    auto* ctx = impl.runtime->Context();
    const auto frameSerial = impl.runtime->FrameSlots().ActiveFrameSerial();
    const auto& env = view.environment;

    if (view.drawItems.empty() && !env.sky.enabled && !view.debugDraw)
        return;

    Scene::RenderLightingData lighting = view.lighting;
    const bool hasValidDirectional = NormalizeDirectionalLight(lighting);
    if (view.lighting.directionalEnabled && !hasValidDirectional)
        LOG_CAT_DEBUG(Render, "Submit: zero-length directional light disabled");

    // Only one shadow-casting view per frame owns the shadow map.
    const auto& quality = impl.quality.applied;
    const bool shadowRequested = !view.drawItems.empty() && lighting.directionalEnabled && lighting.shadowsEnabled &&
                                 quality.shadows.enabled;
    if (shadowRequested && impl.shadowSubmitAcceptedThisFrame)
    {
        ++impl.currentFrameDiagnostics.additionalFrameSubmitsRejected;
        LOG_CAT_DEBUG(Render, "Submit: additional shadow-enabled Submit rejected");
        return;
    }
    if (shadowRequested)
        impl.shadowSubmitAcceptedThisFrame = true;

    DrawList list = BuildDrawList(impl, camera, view.drawItems);
    // The camera's passes draw only what it can see; the shadow passes take
    // the whole list, since a caster out of view can shade what is in it.
    const DrawList sceneList = CullDrawListToView(list,
                                                  camera.viewProj,
                                                  impl.currentFrameDiagnostics.viewCulledDrawItems);

    // ── Targets ─────────────────────────────────────────────────────
    // The render scale shrinks the offscreen scene; tone mapping upsamples
    // it to the back buffer. Without tone mapping there is no offscreen
    // target, so the scene is drawn at full size.
    const auto& scDesc = impl.runtime->SwapChain()->GetDesc();
    SceneTarget target = BackBufferSceneTarget(impl);
    if (env.post.toneMapper != Scene::ToneMapper::None)
    {
        const float scale = quality.resolution.renderScale;
        const auto scaled = [scale](std::uint32_t size) {
            return std::max(1u, static_cast<std::uint32_t>(std::lround(size * scale)));
        };
        if (EnsureHdrTarget(impl, scaled(scDesc.Width), scaled(scDesc.Height)))
        {
            target = {Gfx::ResourceFormat::Rgba16Float, Gfx::ResourceFormat::Depth32Float, true};
            target.reflectionInputs = quality.screenSpaceReflections.enabled &&
                                      EnsureReflectionInputs(impl);
            impl.currentFrameDiagnostics.sceneTargetWidth = impl.hdrTarget.width;
            impl.currentFrameDiagnostics.sceneTargetHeight = impl.hdrTarget.height;
        }
    }

    // After a cut, what temporal anti-aliasing kept, and where each entity
    // was, belong to another picture.
    if (view.cameraCut)
        ForgetTemporalAAHistory(impl);

    // Temporal anti-aliasing moves the camera by less than a pixel each
    // frame: everything drawn into the scene follows the jittered copy,
    // while the draw list, the shadow cascades and the debug lines keep the
    // camera as given.
    // Motion blur needs the same motion vectors, with or without it.
    Scene::Camera drawCamera = camera;
    TemporalAAFrame temporalAA{};
    const bool motionBlur = target.hdr && WantsMotionBlur(quality.motionBlur, env.post.motionBlur);
    if (target.hdr)
        target.motionVectors = PrepareTemporalAA(
            impl, quality.antiAliasing, motionBlur, drawCamera, temporalAA);
    // Depth of field runs on the HDR scene before bloom, with the camera as
    // drawn.
    impl.depthOfField.active = false;
    if (target.hdr)
        PrepareDepthOfField(impl, quality.depthOfField, env.post.depthOfField, drawCamera);
    // Motion blur follows it, along the motion the opaque draws write.
    impl.motionBlur.active = false;
    if (motionBlur)
        PrepareMotionBlur(impl, quality.motionBlur, env.post.motionBlur, drawCamera, temporalAA);

    // ── Shadow projection ───────────────────────────────────────────
    // The cascades always follow the camera; a camera that cannot be fitted
    // (singular matrix) simply renders without shadows this frame.
    FrameSetup setup{};
    setup.hdr = target.hdr;
    bool shadowActive = false;
    if (shadowRequested)
    {
        const auto cascades = FitShadowCascades(camera,
                                                lighting.directional.direction,
                                                quality.shadows.maxDistance,
                                                impl.shadowSettings.casterPullback,
                                                quality.shadows.resolution,
                                                quality.shadows.cascades);
        if (cascades.count > 0u &&
            EnsureShadowMap(impl, quality.shadows.resolution, cascades.count))
        {
            shadowActive = true;
            setup.cascades = cascades;
            auto& diag = impl.currentFrameDiagnostics;
            ++diag.shadowCameraFitted;
            diag.shadowMapWidth = impl.shadow.width;
            diag.shadowMapHeight = impl.shadow.height;
            diag.shadowCascades = impl.shadow.cascades;
        }
    }

    // The local lights go into their texture and the camera's clusters
    // first, since the probe's faces read them too.
    PrepareLocalLights(impl, lighting, camera.position);
    // Their shadows are drawn before the lights' texture is filled, so a
    // light whose layers could not be drawn goes in without them.
    PrepareLocalShadows(
        impl, lighting, quality.localShadows, camera.viewProj, camera.position, camera.projection);
    RenderLocalShadowGraph(impl, list);
    // The decals go into the lights' texture and clusters with them.
    PrepareDecals(impl, view.decals, drawCamera);
    GpuFloat4 clusterGrid{};
    GpuFloat4 clusterDepth{};
    RenderLocalLightGraph(impl,
                          drawCamera,
                          target.hdr ? impl.hdrTarget.width : scDesc.Width,
                          target.hdr ? impl.hdrTarget.height : scDesc.Height,
                          clusterGrid,
                          clusterDepth);

    // Drawn first: the scene reads the sky's maps and the probe's. The
    // probe is lit by the sky's maps, so it comes after them.
    (void)PrepareEnvironment(impl, env, lighting);
    (void)PrepareReflectionProbe(impl, view, lighting);
    PrepareIrradianceVolume(impl, view, lighting);
    GpuFrameConstants frame = BuildFrameConstants(impl, drawCamera, lighting, env, setup);
    frame.clusterGrid = clusterGrid;
    frame.clusterDepth = clusterDepth;
    frame.decals = {static_cast<float>(impl.decals.count),
                    impl.decals.pictures.IsValid() ? 1.0f : 0.0f,
                    0.0f,
                    0.0f};
    FillIrradianceConstants(impl, view, frame);
    if (temporalAA.active)
    {
        Store(frame.prevViewProj, temporalAA.previousViewProj);
        Store(frame.unjitteredViewProj, temporalAA.unjitteredViewProj);
    }

    // Ambient occlusion needs the offscreen depth; the opaque draws read it
    // at its scale of the scene's size.
    AmbientOcclusionFrame ambientOcclusion{};
    if (target.hdr &&
        PrepareAmbientOcclusion(impl,
                                quality.ambientOcclusion,
                                {impl.hdrTarget.width, impl.hdrTarget.height},
                                ambientOcclusion))
        frame.lightCounts.z = ambientOcclusion.scale;
    // Contact shadows sharpen the sun's shadow where the map is too coarse,
    // so they run only while the sun casts one.
    ContactShadowFrame contactShadows{};
    if (target.hdr && shadowActive &&
        PrepareContactShadows(impl,
                              quality.contactShadows,
                              drawCamera,
                              lighting.directional.direction,
                              contactShadows))
        frame.lightCounts.w = contactShadows.scale;
    // Volumetric fog lights its grid with the shadow map, so the scene and
    // the sky read the fog from it in place of the height fog.
    VolumetricFogFrame volumetricFog{};
    if (target.hdr &&
        PrepareVolumetricFog(
            impl, quality.volumetricFog, env.fog, lighting.directionalEnabled, volumetricFog))
    {
        frame.fogParams2.y = volumetricFog.range;
        frame.fogParams2.z = static_cast<float>(volumetricFog.cells[2]);
    }

    // Under temporal anti-aliasing GTAO moves its noise each frame, and the
    // resolve averages it out.
    if (temporalAA.active)
        ambientOcclusion.noiseIndex = temporalAA.noiseIndex;

    // Where each particle was born, before the transparent pass draws them.
    PrepareParticles(impl, view.particleEmitters, drawCamera);

    // ── Passes ──────────────────────────────────────────────────────
    // A map that could not be drawn would hold stale depth.
    if (shadowActive)
        shadowActive = RenderShadowGraph(impl, list, setup.cascades);
    (void)RenderSceneGraph(impl,
                           sceneList,
                           target,
                           frame,
                           shadowActive,
                           env.sky.enabled,
                           {ambientOcclusion, contactShadows, volumetricFog, temporalAA},
                           drawCamera);
    if (temporalAA.active)
    {
        std::vector<const Scene::DrawItem*> drawn;
        drawn.reserve(list.opaque.size());
        for (const auto& record : list.opaque)
            drawn.push_back(record.item);
        FinishTemporalAAFrame(impl, temporalAA, drawn);
    }

    Diligent::ITextureView* debugAtlas = nullptr;
    if (view.debugDraw)
    {
        if (view.debugFont && !view.debugDraw->labels.empty())
            debugAtlas = impl.overlayRenderer.TextureForDraw(view.debugFont->atlas, frameSerial);
        auto& pass = impl.debugPass;
        pass.batches.Build(*view.debugDraw, camera.viewProj, scDesc.Width, scDesc.Height,
                           debugAtlas ? &view.debugFont->metrics : nullptr);
        if (target.hdr)
        {
            auto* rtv = impl.hdrTarget.rtv;
            ctx->SetRenderTargets(1, &rtv, impl.hdrTarget.dsv,
                                  Diligent::RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
            ctx->SetViewports(1, nullptr, 0, 0);
            ctx->SetScissorRects(0, nullptr, 0, 0);
        }
        else
        {
            BindBackBuffer(impl, ctx);
        }
        pass.DrawWorld(*impl.runtime->Device(),
                       *ctx,
                       target.hdr ? impl.hdrTarget.colorFormat : scDesc.ColorBufferFormat,
                       target.hdr ? impl.hdrTarget.depthFormat : scDesc.DepthBufferFormat,
                       debugAtlas);
    }
    if (target.hdr)
        RenderFrameGraph(impl, env.post, view.frameSeconds);
    if (view.debugDraw && (!impl.debugPass.batches.screen.empty() || !impl.debugPass.batches.text.screen.empty()))
    {
        BindBackBuffer(impl, ctx);
        impl.debugPass.DrawScreen(*impl.runtime->Device(), *ctx, scDesc.ColorBufferFormat, scDesc.DepthBufferFormat, debugAtlas);
    }
}

} // namespace SagaEngine::Render::Backend
