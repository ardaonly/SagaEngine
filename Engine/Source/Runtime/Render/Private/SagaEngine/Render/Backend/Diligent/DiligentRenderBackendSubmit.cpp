// SPDX-License-Identifier: MPL-2.0
/// @file DiligentRenderBackendSubmit.cpp
/// @brief Scene submission: shadow pass, main pass, sky and tone mapping.
///
/// Submit() runs these steps in order; each is its own function so a new
/// pass (bloom, FXAA, cascades) is added as one more step, not by growing
/// one loop:
///   1. BuildDrawList       — resolve handles, reject invalid items, order draws.
///   2. WriteFrameConstants — camera, lights, environment (once per Submit).
///   3. RenderShadowGraph   — directional shadow map, fitted to the camera,
///                            as a render graph of its own.
///   4. RenderScenePass     — opaque, sky, transparent into the view target.
///   5. RenderFrameGraph    — the render graph: tone mapping from the HDR
///                            target to the back buffer (only when HDR is on).
///
/// The quality settings (impl.quality.applied) decide whether the shadow
/// pass runs, the map size, its reach, the filter width and the size of
/// the HDR target relative to the back buffer.

#include "SagaEngine/Core/Profiling/ProfilerMacros.h"
#include "SagaEngine/Render/Backend/DebugFont.h"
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

/// Runs the passes that already moved into the render graph, after the
/// native passes have drawn the scene.
void RenderFrameGraph(Impl& impl, const Scene::PostProcessData& post)
{
    auto& graph = impl.frameGraph;
    graph.Clear();
    if (!AddPostProcessPasses(impl, post))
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
    if (!m_Impl->runtime->IsInitialized() || !m_Impl->runtime->Context() || !m_Impl->frameCB ||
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

    // ── Targets ─────────────────────────────────────────────────────
    // The render scale shrinks the offscreen scene; tone mapping upsamples
    // it to the back buffer. Without tone mapping there is no offscreen
    // target, so the scene is drawn at full size.
    const auto& scDesc = impl.runtime->SwapChain()->GetDesc();
    SceneTarget target{scDesc.ColorBufferFormat, scDesc.DepthBufferFormat, false};
    if (env.post.toneMapper != Scene::ToneMapper::None)
    {
        const float scale = quality.resolution.renderScale;
        const auto scaled = [scale](std::uint32_t size) {
            return std::max(1u, static_cast<std::uint32_t>(std::lround(size * scale)));
        };
        if (EnsureHdrTarget(impl, scaled(scDesc.Width), scaled(scDesc.Height)))
        {
            target = {impl.hdrTarget.colorFormat, impl.hdrTarget.depthFormat, true};
            impl.currentFrameDiagnostics.sceneTargetWidth = impl.hdrTarget.width;
            impl.currentFrameDiagnostics.sceneTargetHeight = impl.hdrTarget.height;
        }
    }

    // ── Shadow projection ───────────────────────────────────────────
    // The map always follows the camera; a camera that cannot be fitted
    // (singular matrix) simply renders without shadows this frame.
    FrameSetup setup{};
    setup.hdr = target.hdr;
    bool shadowActive = false;
    if (shadowRequested)
    {
        CameraFittedShadowInput fit{};
        fit.lightDirection = lighting.directional.direction;
        fit.cameraViewProj = camera.viewProj;
        fit.cameraPosition = camera.position;
        fit.maxDistance = quality.shadows.maxDistance;
        fit.casterPullback = impl.shadowSettings.casterPullback;
        fit.resolution = quality.shadows.resolution;
        const auto fitted = BuildCameraFittedShadowViewProjection(fit);
        if (fitted.fitted && EnsureShadowMap(impl, quality.shadows.resolution))
        {
            shadowActive = true;
            setup.lightViewProj = fitted.viewProj;
            setup.shadowMetrics = fitted.metrics;
            ++impl.currentFrameDiagnostics.shadowCameraFitted;
            impl.currentFrameDiagnostics.shadowMapWidth = impl.shadow.width;
            impl.currentFrameDiagnostics.shadowMapHeight = impl.shadow.height;
        }
    }

    // Drawn first: the cube passes leave no render target bound. The probe
    // is lit by the sky's maps, so it comes after them.
    const bool environmentDrawn = PrepareEnvironment(impl, env, lighting);
    const bool probeDrawn = PrepareReflectionProbe(impl, ctx, view, lighting, frameSerial);
    if (environmentDrawn || probeDrawn || !target.hdr)
        BindBackBuffer(impl, ctx);
    WriteFrameConstants(impl, ctx, camera, lighting, env, setup);
    if (!impl.shadow.texture.IsValid())
        (void)EnsureShadowFallback(impl, ctx);

    // ── Passes ──────────────────────────────────────────────────────
    if (shadowActive)
    {
        // A map that could not be drawn would hold stale depth.
        shadowActive = RenderShadowGraph(impl, list, setup.lightViewProj);
        BindBackBuffer(impl, ctx);
    }

    if (target.hdr)
    {
        auto* rtv = impl.hdrTarget.rtv;
        ctx->SetRenderTargets(1, &rtv, impl.hdrTarget.dsv,
                              Diligent::RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
        constexpr float kTransparent[4] = {0.0f, 0.0f, 0.0f, 0.0f};
        ctx->ClearRenderTarget(rtv, kTransparent,
                               Diligent::RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
        ctx->ClearDepthStencil(impl.hdrTarget.dsv, Diligent::CLEAR_DEPTH_FLAG, 1.0f, 0,
                               Diligent::RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
        ctx->SetViewports(1, nullptr, 0, 0);
        ctx->SetScissorRects(0, nullptr, 0, 0);
    }

    {
        SAGA_PROFILE_BLOCK("Render::OpaquePass");
        const GpuPassTiming timing(impl, "Opaque");
        DrawSceneRecords(impl, ctx, list.opaque, target, shadowActive, frameSerial);
    }
    if (env.sky.enabled)
    {
        const GpuPassTiming timing(impl, "Sky");
        RenderSky(impl, ctx, target);
    }
    {
        SAGA_PROFILE_BLOCK("Render::TransparentPass");
        const GpuPassTiming timing(impl, "Transparent");
        DrawSceneRecords(impl, ctx, list.transparent, target, shadowActive, frameSerial);
    }

    Diligent::ITextureView* debugAtlas = nullptr;
    if (view.debugDraw)
    {
        if (view.debugFont && !view.debugDraw->labels.empty())
            debugAtlas = impl.overlayRenderer.TextureForDraw(view.debugFont->atlas, frameSerial);
        auto& pass = impl.debugPass;
        pass.batches.Build(*view.debugDraw, camera.viewProj, scDesc.Width, scDesc.Height,
                           debugAtlas ? &view.debugFont->metrics : nullptr);
        pass.DrawWorld(*impl.runtime->Device(), *ctx, target.colorFormat, target.depthFormat, debugAtlas);
    }
    if (target.hdr)
        RenderFrameGraph(impl, env.post);
    if (view.debugDraw && (!impl.debugPass.batches.screen.empty() || !impl.debugPass.batches.text.screen.empty()))
    {
        BindBackBuffer(impl, ctx);
        impl.debugPass.DrawScreen(*impl.runtime->Device(), *ctx, scDesc.ColorBufferFormat, scDesc.DepthBufferFormat, debugAtlas);
    }
}

} // namespace SagaEngine::Render::Backend
