// SPDX-License-Identifier: MPL-2.0
/// @file DiligentScenePasses.cpp
/// @brief The draw list, the frame constants and the scene targets of the
///        scene passes.

#include "SagaEngine/Render/Backend/Diligent/DiligentScenePasses.h"

#include "SagaEngine/Core/Profiling/ProfilerMacros.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <memory>

namespace SagaEngine::Render::Backend
{

using ::SagaEngine::Math::Mat4;
using ::SagaEngine::Math::Vec3;
using Impl = DiligentBackendState;

namespace
{

// ─── Small conversions ───────────────────────────────────────────────

[[nodiscard]] GpuFloat4 F4(float x, float y, float z, float w) noexcept
{
    return {x, y, z, w};
}

[[nodiscard]] GpuFloat4 F4(const Vec3& v, float w) noexcept
{
    return {v.x, v.y, v.z, w};
}

void Store(GpuFloat4x4& dst, const Mat4& src) noexcept
{
    std::memcpy(dst.m, src.Data(), sizeof(dst.m));
}

/// Rows of the inverse-transpose of the model's upper 3x3.
bool ComputeNormalMatrixRows(const Mat4& model, NormalMatrixRows& outRows) noexcept
{
    const float a00 = model.At(0, 0), a01 = model.At(0, 1), a02 = model.At(0, 2);
    const float a10 = model.At(1, 0), a11 = model.At(1, 1), a12 = model.At(1, 2);
    const float a20 = model.At(2, 0), a21 = model.At(2, 1), a22 = model.At(2, 2);
    if (!std::isfinite(a00) || !std::isfinite(a01) || !std::isfinite(a02) ||
        !std::isfinite(a10) || !std::isfinite(a11) || !std::isfinite(a12) ||
        !std::isfinite(a20) || !std::isfinite(a21) || !std::isfinite(a22))
    {
        return false;
    }

    const float c00 =  (a11 * a22 - a12 * a21);
    const float c01 = -(a10 * a22 - a12 * a20);
    const float c02 =  (a10 * a21 - a11 * a20);
    const float c10 = -(a01 * a22 - a02 * a21);
    const float c11 =  (a00 * a22 - a02 * a20);
    const float c12 = -(a00 * a21 - a01 * a20);
    const float c20 =  (a01 * a12 - a02 * a11);
    const float c21 = -(a00 * a12 - a02 * a10);
    const float c22 =  (a00 * a11 - a01 * a10);

    const float det = a00 * c00 + a01 * c01 + a02 * c02;
    if (std::fabs(det) < 1.0e-6f)
        return false;

    const float invDet = 1.0f / det;
    outRows.rows[0] = {c00 * invDet, c01 * invDet, c02 * invDet, 0.0f};
    outRows.rows[1] = {c10 * invDet, c11 * invDet, c12 * invDet, 0.0f};
    outRows.rows[2] = {c20 * invDet, c21 * invDet, c22 * invDet, 0.0f};
    return true;
}

} // namespace

[[nodiscard]] bool NormalizeDirectionalLight(Scene::RenderLightingData& lighting) noexcept
{
    if (!lighting.directionalEnabled)
        return false;

    const float lenSq = lighting.directional.direction.LengthSq();
    if (lenSq < 1.0e-6f)
    {
        lighting.directionalEnabled = false;
        lighting.shadowsEnabled = false;
        return false;
    }

    lighting.directional.direction =
        lighting.directional.direction * (1.0f / std::sqrt(lenSq));
    return true;
}

namespace
{

// ─── Draw list ───────────────────────────────────────────────────────

[[nodiscard]] float ViewDistanceSq(const Scene::DrawItem& item,
                                   const Vec3& cameraPosition) noexcept
{
    if (item.distanceSq > 0.0f)
        return item.distanceSq;
    const float* m = item.model.Data();
    const Vec3 delta{m[12] - cameraPosition.x, m[13] - cameraPosition.y,
                     m[14] - cameraPosition.z};
    return delta.LengthSq();
}

} // namespace

std::uint8_t SelectMeshLod(const MeshGPU& mesh,
                           const Mat4& model,
                           const Mat4& projection,
                           float distance,
                           float scale,
                           std::uint8_t minimum) noexcept
{
    const std::uint8_t last = mesh.lodCount > 0u ? static_cast<std::uint8_t>(mesh.lodCount - 1u)
                                                 : 0u;
    std::uint8_t lod = std::min(minimum, last);
    // An orthographic view has no distance to judge detail by.
    const float* p = projection.Data();
    if (last == 0u || p[11] == 0.0f || !(scale > 0.0f) || !std::isfinite(distance))
        return lod;
    const float* m = model.Data();
    const auto axis = [m](int column) {
        return std::sqrt(m[column * 4] * m[column * 4] + m[column * 4 + 1] * m[column * 4 + 1] +
                         m[column * 4 + 2] * m[column * 4 + 2]);
    };
    const float size = std::max({axis(0), axis(1), axis(2)});
    // p[5] is 1 / tan(half the vertical view); a 60 degree view gives sqrt(3).
    constexpr float kReferenceZoom = 1.7320508f;
    const float zoom = std::fabs(p[5]) / kReferenceZoom;
    if (!(size > 0.0f) || !(zoom > 0.0f))
        return lod;
    const float judged = distance / (size * zoom * scale);
    for (std::uint8_t level = static_cast<std::uint8_t>(lod + 1u); level <= last; ++level)
    {
        if (judged < mesh.lods[level].distance)
            break;
        lod = level;
    }
    return lod;
}

DrawList BuildDrawList(Impl& impl,
                       const Scene::Camera& camera,
                       const std::vector<Scene::DrawItem>& items)
{
    SAGA_PROFILE_BLOCK("Render::BuildDrawList");
    DrawList list;
    list.opaque.reserve(items.size());
    auto& diag = impl.currentFrameDiagnostics;
    const float lodScale = impl.quality.applied.geometry.lodDistanceScale *
                           (camera.lodBias > 0.0f ? camera.lodBias : 1.0f);

    for (const auto& item : items)
    {
        auto meshIt = impl.meshCache.find(item.mesh);
        if (meshIt == impl.meshCache.end())
        {
            ++diag.rejectedDrawItems;
            continue;
        }
        auto matIt = impl.materialCache.find(item.material);
        if (matIt == impl.materialCache.end())
        {
            ++diag.rejectedDrawItems;
            continue;
        }

        DrawRecord record{};
        record.item = &item;
        record.mesh = &meshIt->second;
        record.material = &matIt->second;
        record.skinned = item.boneMatrices != nullptr && item.boneCount > 0;
        record.viewDistanceSq = ViewDistanceSq(item, camera.position);
        record.lod = SelectMeshLod(*record.mesh,
                                   item.model,
                                   camera.projection,
                                   std::sqrt(record.viewDistanceSq),
                                   lodScale,
                                   item.lod);

        if (IsLit(record.material->shadingModel) &&
            !ComputeNormalMatrixRows(item.model, record.normalRows))
        {
            ++diag.rejectedDrawItems;
            ++diag.invalidNormalTransformDraws;
            continue;
        }

        if (IsTransparentQueue(record.material->renderQueue))
            list.transparent.push_back(record);
        else
            list.opaque.push_back(record);
    }

    // Alpha-tested after opaque; submission order is kept inside a queue so
    // coplanar geometry resolves the same way it always has.
    std::stable_sort(list.opaque.begin(), list.opaque.end(),
        [](const DrawRecord& a, const DrawRecord& b)
        {
            return a.material->renderQueue < b.material->renderQueue;
        });
    std::stable_sort(list.transparent.begin(), list.transparent.end(),
        [](const DrawRecord& a, const DrawRecord& b)
        {
            if (a.material->renderQueue != b.material->renderQueue)
                return a.material->renderQueue < b.material->renderQueue;
            // Sprites go by their layer and order, as painted.
            if (a.item->sortLayer != b.item->sortLayer) return a.item->sortLayer < b.item->sortLayer;
            if (a.item->sortOrder != b.item->sortOrder) return a.item->sortOrder < b.item->sortOrder;
            return a.viewDistanceSq > b.viewDistanceSq;
        });
    return list;
}

bool BoundsTouchView(const MeshAabb& bounds,
                     const Mat4& model,
                     const Mat4& viewProj,
                     bool cullDepth,
                     float margin) noexcept
{
    const auto toClip = viewProj * model;
    const float side = 1.0f + margin;
    std::uint32_t inside = 0u; // Bit p: some corner is inside plane p.
    for (std::uint32_t corner = 0; corner < 8u; ++corner)
    {
        const Vec3 local{
            bounds.centre.x + ((corner & 1u) ? bounds.halfExtents.x : -bounds.halfExtents.x),
            bounds.centre.y + ((corner & 2u) ? bounds.halfExtents.y : -bounds.halfExtents.y),
            bounds.centre.z + ((corner & 4u) ? bounds.halfExtents.z : -bounds.halfExtents.z)};
        const auto clip = toClip.TransformPointHomogeneous(local);
        const float x = clip[0];
        const float y = clip[1];
        const float z = clip[2];
        const float w = clip[3];
        const float reach = w * side;
        inside |= (x >= -reach ? 1u : 0u) | (x <= reach ? 2u : 0u) | (y >= -reach ? 4u : 0u) |
                  (y <= reach ? 8u : 0u) | (z >= 0.0f ? 16u : 0u) | (z <= w ? 32u : 0u);
    }
    const std::uint32_t needed = cullDepth ? 63u : 15u;
    return (inside & needed) == needed;
}

namespace
{
/// Temporal anti-aliasing moves the camera by up to half a pixel after the
/// test. A hundredth of the view covers that in any view at least 100
/// pixels across, and keeps only a thin band of extra draws in a large one.
constexpr float kViewCullMargin = 0.01f;

void KeepVisible(const std::vector<DrawRecord>& records,
                 const Mat4& viewProj,
                 std::vector<DrawRecord>& kept,
                 std::uint32_t& culled)
{
    kept.reserve(records.size());
    for (const auto& record : records)
    {
        if (!record.skinned && record.mesh->hasBounds &&
            !BoundsTouchView(
                record.mesh->bounds, record.item->model, viewProj, true, kViewCullMargin))
        {
            ++culled;
            continue;
        }
        kept.push_back(record);
    }
}
} // namespace

DrawList CullDrawListToView(const DrawList& list, const Mat4& viewProj, std::uint32_t& culled)
{
    SAGA_PROFILE_BLOCK("Render::CullDrawListToView");
    DrawList visible;
    KeepVisible(list.opaque, viewProj, visible.opaque, culled);
    KeepVisible(list.transparent, viewProj, visible.transparent, culled);
    return visible;
}

// ─── Frame constants ─────────────────────────────────────────────────

GpuFrameConstants BuildFrameConstants(Impl& impl,
                                      const Scene::Camera& camera,
                                      const Scene::RenderLightingData& lighting,
                                      const Scene::RenderEnvironmentData& env,
                                      const FrameSetup& setup)
{
    SAGA_PROFILE_BLOCK("Render::BuildFrameConstants");
    auto frame = std::make_unique<GpuFrameConstants>();
    Store(frame->viewProj, camera.viewProj);
    Mat4 invViewProj;
    if (!camera.viewProj.InverseChecked(invViewProj))
        invViewProj = Mat4::Identity();
    Store(frame->invViewProj, invViewProj);
    // Without temporal anti-aliasing nothing moved and nothing is jittered.
    Store(frame->prevViewProj, camera.viewProj);
    Store(frame->unjitteredViewProj, camera.viewProj);
    const auto& cascades = setup.cascades;
    for (std::uint32_t i = 0; i < cascades.count; ++i)
        Store(frame->cascadeViewProj[i], cascades.viewProj[i]);
    frame->cameraPosition = F4(camera.position, 1.0f);

    frame->lightDirection = F4(lighting.directional.direction,
                               lighting.directionalEnabled ? 1.0f : 0.0f);
    frame->lightColor = F4(lighting.directional.color, lighting.directional.intensity);
    frame->ambientColor = F4(lighting.ambient.color, lighting.ambient.intensity);
    frame->hemisphereSky = F4(env.hemisphere.skyColor, env.hemisphere.enabled ? 1.0f : 0.0f);
    frame->hemisphereGround = F4(env.hemisphere.groundColor, env.hemisphere.intensity);

    const auto& shadowQuality = impl.quality.applied.shadows;
    const std::uint32_t shadowRes = impl.shadow.width > 0 ? impl.shadow.width
                                                          : shadowQuality.resolution;
    frame->shadowParams = F4(kShadowCascadeBlendBand,
                             0.0f,
                             1.0f / static_cast<float>(shadowRes),
                             static_cast<float>(std::min(shadowQuality.filterRadius,
                                                         Quality::kMaxShadowFilterRadius)));
    float splits[kSceneMaxShadowCascades]{};
    float depthBias[kSceneMaxShadowCascades]{};
    float normalOffset[kSceneMaxShadowCascades]{};
    for (std::uint32_t i = 0; i < cascades.count; ++i)
    {
        const ShadowBiasParams bias =
            ComputeShadowBiasParams(cascades.metrics[i], impl.shadowSettings.bias);
        splits[i] = cascades.splits[i];
        depthBias[i] = bias.depthBiasNdc;
        normalOffset[i] = bias.normalOffsetWorld;
    }
    frame->cameraForward = F4(cascades.cameraForward, static_cast<float>(cascades.count));
    frame->cascadeSplits = F4(splits[0], splits[1], splits[2], splits[3]);
    frame->cascadeDepthBias = F4(depthBias[0], depthBias[1], depthBias[2], depthBias[3]);
    frame->cascadeNormalOffset =
        F4(normalOffset[0], normalOffset[1], normalOffset[2], normalOffset[3]);

    frame->fogColor = F4(env.fog.color, env.fog.enabled ? 1.0f : 0.0f);
    frame->fogParams = F4(std::max(env.fog.density, 0.0f),
                          std::max(env.fog.heightFalloff, 0.0f),
                          env.fog.baseHeight,
                          std::max(env.fog.startDistance, 0.0f));
    frame->fogParams2 = F4(std::clamp(env.fog.maxOpacity, 0.0f, 1.0f), 0.0f, 0.0f, 0.0f);

    frame->skyZenith = F4(env.sky.zenithColor, env.sky.enabled ? 1.0f : 0.0f);
    frame->skyHorizon = F4(env.sky.horizonColor,
                           std::clamp(env.sky.sunDiskSize, 0.0f, 0.999999f));
    frame->skyGround = F4(env.sky.groundColor, std::max(env.sky.sunDiskIntensity, 0.0f));

    frame->postParams = F4(std::max(env.post.exposure, 0.0f),
                           static_cast<float>(env.post.toneMapper),
                           setup.hdr ? 1.0f : 0.0f, 0.0f);

    // The lights PrepareLocalLights picked for the camera, the same for
    // every view of the frame; the clusters are the camera's alone.
    frame->lightCounts = F4(static_cast<float>(impl.localLights.count), 0.0f, 0.0f, 0.0f);
    frame->lightCounts.y = EnvironmentMipCount(impl);

    const auto& probe = impl.environment.probe;
    if (probe.active)
    {
        frame->probeBoxMin = F4(probe.drawn.boxMin, 1.0f);
        frame->probeBoxMax = F4(probe.drawn.boxMax,
                                static_cast<float>(probe.maps.specularMips));
        frame->probePosition = F4(probe.drawn.position, std::max(probe.drawn.blendDistance, 0.0f));
    }
    return *frame;
}

// ─── Shadow cascades ─────────────────────────────────────────────────

ShadowCascades FitShadowCascades(const Scene::Camera& camera,
                                 const Vec3& lightDirection,
                                 float maxDistance,
                                 float casterPullback,
                                 std::uint32_t resolution,
                                 std::uint32_t count) noexcept
{
    ShadowCascades cascades{};
    const auto axis = ComputeCameraViewAxis(camera.viewProj, camera.position);
    if (!axis.valid)
        return cascades;
    const std::uint32_t n = std::clamp(count, 1u, kSceneMaxShadowCascades);
    const auto splits =
        ComputeCascadeSplits(axis.nearDepth, maxDistance, n, kShadowCascadeSplitLambda);

    float begin = 0.0f;   // where the cascade's own slice starts
    float covered = 0.0f; // where its map has to start, its blend band included
    for (std::uint32_t i = 0; i < n; ++i)
    {
        CameraFittedShadowInput fit{};
        fit.lightDirection = lightDirection;
        fit.cameraViewProj = camera.viewProj;
        fit.cameraPosition = camera.position;
        fit.minDistance = covered;
        fit.maxDistance = splits[i];
        fit.casterPullback = casterPullback;
        fit.resolution = resolution;
        const auto fitted = BuildCameraFittedShadowViewProjection(fit);
        if (!fitted.fitted)
            return {};
        cascades.viewProj[i] = fitted.viewProj;
        cascades.metrics[i] = fitted.metrics;
        cascades.splits[i] = splits[i];
        // The next cascade also covers the band where this one fades into it.
        covered = splits[i] - (splits[i] - begin) * kShadowCascadeBlendBand;
        begin = splits[i];
    }
    cascades.count = n;
    cascades.cameraForward = axis.forward;
    return cascades;
}

// ─── Render targets ──────────────────────────────────────────────────

bool EnsureHdrTarget(Impl& impl, std::uint32_t width, std::uint32_t height)
{
    auto& target = impl.hdrTarget;
    if (target.color.IsValid() && target.width == width && target.height == height)
        return true;
    ReleaseHdrTarget(impl);
    if (!impl.graphics)
        return false;

    // Made on the graphics adapter so the render graph can read the scene.
    Gfx::TextureDesc colorDesc;
    colorDesc.debugName = "HdrSceneColor";
    colorDesc.width = width;
    colorDesc.height = height;
    colorDesc.format = Gfx::ResourceFormat::Rgba16Float;
    colorDesc.usage = Gfx::TextureUsageFlags::RenderTarget | Gfx::TextureUsageFlags::Sampled;
    target.color = impl.graphics->CreateTexture(colorDesc);

    Gfx::TextureDesc depthDesc = colorDesc;
    depthDesc.debugName = "HdrSceneDepth";
    depthDesc.format = Gfx::ResourceFormat::Depth32Float;
    // GTAO reads the depth the opaque draws leave.
    depthDesc.usage = Gfx::TextureUsageFlags::DepthStencil | Gfx::TextureUsageFlags::Sampled;
    target.depth = impl.graphics->CreateTexture(depthDesc);

    auto* color = impl.graphics->ResolveNativeTexture(target.color);
    auto* depth = impl.graphics->ResolveNativeTexture(target.depth);
    target.rtv = color ? color->GetDefaultView(Diligent::TEXTURE_VIEW_RENDER_TARGET) : nullptr;
    target.dsv = depth ? depth->GetDefaultView(Diligent::TEXTURE_VIEW_DEPTH_STENCIL) : nullptr;
    if (!target.rtv || !target.dsv)
    {
        LOG_CAT_ERROR(Render, "Submit: failed to create HDR scene target, rendering LDR");
        ReleaseHdrTarget(impl);
        return false;
    }
    target.width  = width;
    target.height = height;
    return true;
}

bool EnsureReflectionInputs(Impl& impl)
{
    auto& target = impl.hdrTarget;
    if (target.normalRoughness.IsValid())
        return true;
    if (!impl.graphics || !target.color.IsValid())
        return false;

    // The opaque pipelines write every target in one format, the scene's.
    Gfx::TextureDesc desc;
    desc.width = target.width;
    desc.height = target.height;
    desc.format = Gfx::ResourceFormat::Rgba16Float;
    desc.usage = Gfx::TextureUsageFlags::RenderTarget | Gfx::TextureUsageFlags::Sampled;
    desc.debugName = "HdrSceneNormalRoughness";
    target.normalRoughness = impl.graphics->CreateTexture(desc);
    desc.debugName = "HdrSceneReflectionWeight";
    target.reflectionWeight = impl.graphics->CreateTexture(desc);
    desc.debugName = "HdrSceneAmbientReflection";
    target.ambientReflection = impl.graphics->CreateTexture(desc);
    if (!target.normalRoughness.IsValid() || !target.reflectionWeight.IsValid() ||
        !target.ambientReflection.IsValid())
    {
        LOG_CAT_ERROR(Render, "Submit: failed to create the reflection inputs");
        ReleaseReflectionInputs(impl);
        return false;
    }
    return true;
}

void ReleaseReflectionInputs(Impl& impl) noexcept
{
    auto& target = impl.hdrTarget;
    for (auto* texture : {&target.normalRoughness, &target.reflectionWeight, &target.ambientReflection})
    {
        if (impl.graphics && texture->IsValid())
            impl.graphics->DestroyTexture(*texture);
        *texture = {};
    }
}

void BindBackBuffer(Impl& impl, Diligent::IDeviceContext* ctx)
{
    auto* rtv = impl.runtime->SwapChain()->GetCurrentBackBufferRTV();
    auto* dsv = impl.runtime->SwapChain()->GetDepthBufferDSV();
    ctx->SetRenderTargets(rtv ? 1u : 0u, rtv ? &rtv : nullptr, dsv,
                          Diligent::RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
    ctx->SetViewports(1, nullptr, 0, 0);
    ctx->SetScissorRects(0, nullptr, 0, 0);
}

} // namespace SagaEngine::Render::Backend
