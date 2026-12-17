// SPDX-License-Identifier: MPL-2.0
/// @file DiligentRenderBackendSubmit.cpp
/// @brief Scene submission: shadow pass, main pass, sky and tone mapping.
///
/// Submit() runs these steps in order; each is its own function so a new
/// pass (bloom, FXAA, cascades) is added as one more step, not by growing
/// one loop:
///   1. BuildDrawList       — resolve handles, reject invalid items, order draws.
///   2. WriteFrameConstants — camera, lights, environment (once per Submit).
///   3. RenderShadowPass    — directional shadow map, fitted to the camera.
///   4. RenderScenePass     — opaque, sky, transparent into the view target.
///   5. RenderFrameGraph    — the render graph: tone mapping from the HDR
///                            target to the back buffer (only when HDR is on).
///
/// The quality settings (impl.quality.applied) decide whether the shadow
/// pass runs, the map size, its reach, the filter width and the size of
/// the HDR target relative to the back buffer.

#include "SagaEngine/Core/Profiling/ProfilerMacros.h"
#include "SagaEngine/Render/Backend/DebugFont.h"
#include "SagaEngine/Render/Backend/Diligent/DiligentRenderBackendPrivate.h"
#include "SagaEngine/Render/Backend/Diligent/DiligentShadowFrustum.h"
#include "SagaEngine/Graphics/Backends/Diligent/DiligentFallbackResources.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <memory>
#include <vector>

namespace SagaEngine::Render::Backend
{

namespace
{

using ::SagaEngine::Math::Mat4;
using ::SagaEngine::Math::Vec3;
using Impl = DiligentBackendState;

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

/// Material base color multiplied by the draw's tint.
[[nodiscard]] MaterialVec4 Tinted(const MaterialVec4& baseColor,
                                  const Scene::DrawItem& item) noexcept
{
    return {baseColor.x * item.tint[0], baseColor.y * item.tint[1],
            baseColor.z * item.tint[2], baseColor.w * item.tint[3]};
}

struct NormalMatrixRows
{
    GpuFloat4 rows[3]{
        {1.0f, 0.0f, 0.0f, 0.0f},
        {0.0f, 1.0f, 0.0f, 0.0f},
        {0.0f, 0.0f, 1.0f, 0.0f},
    };
};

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

[[nodiscard]] float ShadingModelId(OpaqueShadingModel model) noexcept
{
    switch (model)
    {
        case OpaqueShadingModel::LitDiffuse: return kShaderModelLitDiffuse;
        case OpaqueShadingModel::LitPBR:     return kShaderModelLitPBR;
        case OpaqueShadingModel::Unlit:      break;
    }
    return kShaderModelUnlit;
}

[[nodiscard]] bool IsLit(OpaqueShadingModel model) noexcept
{
    return model != OpaqueShadingModel::Unlit;
}

[[nodiscard]] bool IsTransparentQueue(MaterialRenderQueue queue) noexcept
{
    return queue == MaterialRenderQueue::Transparent ||
           queue == MaterialRenderQueue::Overlay;
}

// ─── Draw list ───────────────────────────────────────────────────────

struct DrawRecord
{
    const Scene::DrawItem* item     = nullptr;
    const MeshGPU*         mesh     = nullptr;
    MaterialGPU*           material = nullptr;
    NormalMatrixRows       normalRows{};
    float                  viewDistanceSq = 0.0f;
    bool                   skinned = false;
};

struct DrawList
{
    std::vector<DrawRecord> opaque;       ///< Opaque + alpha-tested, submission order.
    std::vector<DrawRecord> transparent;  ///< Back to front.
};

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

DrawList BuildDrawList(Impl& impl,
                       const Scene::Camera& camera,
                       const Scene::RenderView& view)
{
    SAGA_PROFILE_BLOCK("Render::BuildDrawList");
    DrawList list;
    list.opaque.reserve(view.drawItems.size());
    auto& diag = impl.currentFrameDiagnostics;

    for (const auto& item : view.drawItems)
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
            return a.viewDistanceSq > b.viewDistanceSq;
        });
    return list;
}

// ─── Frame constants ─────────────────────────────────────────────────

void WriteLocalLights(GpuFrameConstants& frame,
                      const Scene::RenderLightingData& lighting,
                      const Vec3& cameraPosition,
                      RenderFrameDiagnostics& diag)
{
    const auto& lights = lighting.localLights;
    std::vector<std::uint32_t> order;
    order.reserve(lights.size());
    for (std::uint32_t i = 0; i < lights.size(); ++i)
    {
        const auto& light = lights[i];
        if (light.intensity > 0.0f && light.range > 0.0f &&
            std::isfinite(light.position.x) && std::isfinite(light.position.y) &&
            std::isfinite(light.position.z))
        {
            order.push_back(i);
        }
    }
    if (order.size() > kSceneMaxLocalLights)
    {
        std::partial_sort(order.begin(), order.begin() + kSceneMaxLocalLights, order.end(),
            [&](std::uint32_t a, std::uint32_t b)
            {
                return (lights[a].position - cameraPosition).LengthSq() <
                       (lights[b].position - cameraPosition).LengthSq();
            });
        diag.localLightsDropped +=
            static_cast<std::uint32_t>(order.size() - kSceneMaxLocalLights);
        order.resize(kSceneMaxLocalLights);
    }

    for (std::uint32_t slot = 0; slot < order.size(); ++slot)
    {
        const auto& light = lights[order[slot]];
        Vec3 dir = light.direction;
        dir = dir.LengthSq() > 1.0e-8f ? dir.Normalized() : Vec3{0.0f, -1.0f, 0.0f};
        const bool spot = light.type == Scene::LocalLightType::Spot;
        auto& gpu = frame.localLights[slot];
        gpu.positionRange  = F4(light.position, light.range);
        gpu.colorIntensity = F4(light.color, light.intensity);
        gpu.directionType  = F4(dir, spot ? 1.0f : 0.0f);
        gpu.cone = F4(std::clamp(light.innerConeCos, -1.0f, 1.0f),
                      std::clamp(light.outerConeCos, -1.0f, 1.0f), 0.0f, 0.0f);
    }
    frame.lightCounts = F4(static_cast<float>(order.size()), 0.0f, 0.0f, 0.0f);
    diag.localLightsUploaded += static_cast<std::uint32_t>(order.size());
}

struct FrameSetup
{
    Mat4 lightViewProj = Mat4::Identity();
    ShadowProjectionMetrics shadowMetrics{};
    bool hdr = false;
};

void WriteFrameConstants(Impl& impl,
                         Diligent::IDeviceContext* ctx,
                         const Scene::Camera& camera,
                         const Scene::RenderLightingData& lighting,
                         const Scene::RenderEnvironmentData& env,
                         const FrameSetup& setup)
{
    SAGA_PROFILE_BLOCK("Render::WriteFrameConstants");
    auto frame = std::make_unique<GpuFrameConstants>();
    Store(frame->viewProj, camera.viewProj);
    Mat4 invViewProj;
    if (!camera.viewProj.InverseChecked(invViewProj))
        invViewProj = Mat4::Identity();
    Store(frame->invViewProj, invViewProj);
    Store(frame->lightViewProj, setup.lightViewProj);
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
    const ShadowBiasParams bias = ComputeShadowBiasParams(setup.shadowMetrics,
                                                          impl.shadowSettings.bias);
    frame->shadowParams = F4(bias.depthBiasNdc,
                             bias.normalOffsetWorld,
                             1.0f / static_cast<float>(shadowRes),
                             static_cast<float>(std::min(shadowQuality.filterRadius,
                                                         Quality::kMaxShadowFilterRadius)));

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

    WriteLocalLights(*frame, lighting, camera.position, impl.currentFrameDiagnostics);

    Diligent::MapHelper<GpuFrameConstants> mapped(
        ctx, impl.frameCB, Diligent::MAP_WRITE, Diligent::MAP_FLAG_DISCARD);
    *mapped = *frame;
}

// ─── Per-draw uploads ────────────────────────────────────────────────

[[nodiscard]] std::uint32_t TextureBits(const MaterialGPU& material) noexcept
{
    std::uint32_t bits = 0;
    if (material.normalTex != TextureHandle::kInvalid)   bits |= kObjectHasNormalMap;
    if (material.mraTex != TextureHandle::kInvalid)      bits |= kObjectHasMRAMap;
    if (material.emissiveTex != TextureHandle::kInvalid) bits |= kObjectHasEmissiveMap;
    return bits;
}

void WriteObjectConstants(Impl& impl,
                          Diligent::IDeviceContext* ctx,
                          const DrawRecord& record,
                          bool sampleShadows)
{
    const MaterialGPU& mat = *record.material;
    const MaterialVec4 base = Tinted(mat.baseColor, *record.item);
    const float emissiveScale = std::max(mat.emissive.w, 0.0f);

    Diligent::MapHelper<GpuObjectConstants> object(
        ctx, impl.objectCB, Diligent::MAP_WRITE, Diligent::MAP_FLAG_DISCARD);
    Store(object->model, record.item->model);
    object->normalRow0 = record.normalRows.rows[0];
    object->normalRow1 = record.normalRows.rows[1];
    object->normalRow2 = record.normalRows.rows[2];
    object->baseColor = F4(base.x, base.y, base.z, base.w);
    object->emissive = F4(mat.emissive.x * emissiveScale, mat.emissive.y * emissiveScale,
                          mat.emissive.z * emissiveScale, 0.0f);
    object->material = F4(mat.metallic, mat.roughness, mat.normalScale, mat.alphaCutoff);
    object->flags = F4(ShadingModelId(mat.shadingModel),
                       sampleShadows ? 1.0f : 0.0f,
                       static_cast<float>(mat.renderQueue),
                       static_cast<float>(TextureBits(mat)));
}

void WriteBonePalette(Impl& impl, Diligent::IDeviceContext* ctx,
                      const Scene::DrawItem& item)
{
    // boneCount is a uint8 (up to 255); the palette holds kSceneMaxBones.
    const std::uint32_t count = std::min<std::uint32_t>(item.boneCount, kSceneMaxBones);
    Diligent::MapHelper<GpuBoneConstants> bones(
        ctx, impl.boneCB, Diligent::MAP_WRITE, Diligent::MAP_FLAG_DISCARD);
    std::memcpy(bones->bones, item.boneMatrices, count * sizeof(GpuFloat4x4));
    if (count < kSceneMaxBones)
    {
        std::memset(&bones->bones[count], 0,
                    (kSceneMaxBones - count) * sizeof(GpuFloat4x4));
    }
}

/// Binds vertex/index buffers and issues the draw. Returns false when a
/// buffer could not be resolved (nothing is drawn then).
[[nodiscard]] bool DrawMesh(Impl& impl,
                            Diligent::IDeviceContext* ctx,
                            const MeshGPU& mesh,
                            std::uint64_t frameSerial,
                            bool& indexed)
{
    auto& resources = impl.runtime->NativeResources();
    auto* vb = resources.ResolveBuffer(mesh.vertexBuffer);
    if (!vb)
        return false;
    resources.MarkBufferUsed(mesh.vertexBuffer, frameSerial);

    Diligent::IBuffer* ib = nullptr;
    indexed = mesh.indexBuffer.IsValid() && mesh.indexCount > 0;
    if (indexed)
    {
        ib = resources.ResolveBuffer(mesh.indexBuffer);
        if (!ib)
            return false;
        resources.MarkBufferUsed(mesh.indexBuffer, frameSerial);
    }

    Diligent::Uint64 offsets[] = {0};
    ctx->SetVertexBuffers(0, 1, &vb, offsets,
                          Diligent::RESOURCE_STATE_TRANSITION_MODE_TRANSITION,
                          Diligent::SET_VERTEX_BUFFERS_FLAG_RESET);
    const auto flags = impl.gpuValidation ? Diligent::DRAW_FLAG_VERIFY_ALL
                                          : Diligent::DRAW_FLAG_NONE;
    if (indexed)
    {
        ctx->SetIndexBuffer(ib, 0, Diligent::RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
        Diligent::DrawIndexedAttribs draw;
        draw.NumIndices = mesh.indexCount;
        draw.IndexType  = Diligent::VT_UINT32;
        draw.Flags      = flags;
        ctx->DrawIndexed(draw);
    }
    else
    {
        Diligent::DrawAttribs draw;
        draw.NumVertices = mesh.vertexCount;
        draw.Flags       = flags;
        ctx->Draw(draw);
    }
    return true;
}

[[nodiscard]] Diligent::ITextureView* ResolveTexture(Impl& impl,
                                                     TextureHandle handle,
                                                     std::uint64_t frameSerial)
{
    if (handle == TextureHandle::kInvalid)
        return nullptr;
    auto it = impl.textureCache.find(handle);
    if (it == impl.textureCache.end())
        return nullptr;
    auto& resources = impl.runtime->NativeResources();
    auto* srv = resources.ResolveTextureSrv(it->second.texture);
    if (srv)
        resources.MarkTextureUsed(it->second.texture, frameSerial);
    return srv;
}

[[nodiscard]] Diligent::ITextureView* WhiteTexture(Impl& impl, std::uint64_t frameSerial)
{
    Gfx::Backends::Diligent::DiligentNativeBindingDiagnostics diagnostics{};
    const auto fallback = impl.runtime->FallbackResources().ResolveWhiteTexture(
        impl.runtime->NativeResources(), diagnostics);
    if (fallback.nativeToken.IsValid())
        impl.runtime->NativeResources().MarkTextureUsed(fallback.nativeToken, frameSerial);
    return fallback.textureView;
}

// ─── Render targets ──────────────────────────────────────────────────

bool EnsureShadowMap(Impl& impl, std::uint32_t resolution)
{
    using namespace Diligent;
    auto& shadow = impl.shadow;
    if (shadow.texture && shadow.width == resolution && shadow.height == resolution)
        return true;

    auto& diag = impl.currentFrameDiagnostics;
    if (shadow.texture)
    {
        ++shadow.recreationCount;
        ++diag.shadowResourceRecreationCount;
        shadow.dsv.Release();
        shadow.srv.Release();
        shadow.texture.Release();
    }

    TextureDesc texDesc;
    texDesc.Name      = "DirectionalShadowMap";
    texDesc.Type      = RESOURCE_DIM_TEX_2D;
    texDesc.Width     = resolution;
    texDesc.Height    = resolution;
    texDesc.MipLevels = 1;
    // A typed depth format: Vulkan barriers derive the image aspect from it.
    texDesc.Format    = TEX_FORMAT_D32_FLOAT;
    texDesc.BindFlags = BIND_DEPTH_STENCIL | BIND_SHADER_RESOURCE;
    texDesc.Usage     = USAGE_DEFAULT;
    impl.runtime->Device()->CreateTexture(texDesc, nullptr, &shadow.texture);
    if (!shadow.texture)
    {
        LOG_CAT_ERROR(Render, "Submit: failed to create directional shadow map");
        return false;
    }

    shadow.dsv = shadow.texture->GetDefaultView(TEXTURE_VIEW_DEPTH_STENCIL);
    shadow.srv = shadow.texture->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE);
    if (!shadow.dsv || !shadow.srv)
    {
        LOG_CAT_ERROR(Render, "Submit: failed to create directional shadow views");
        shadow = {};
        return false;
    }

    shadow.width  = resolution;
    shadow.height = resolution;
    shadow.format = TEX_FORMAT_D32_FLOAT;
    ++shadow.creationCount;
    ++diag.shadowResourceCreationCount;
    return true;
}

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
    depthDesc.usage = Gfx::TextureUsageFlags::DepthStencil;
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

const FullscreenPipelineEntry* FindOrCreateFullscreen(
    std::vector<FullscreenPipelineEntry>& entries,
    Diligent::IRenderDevice& device,
    const FullscreenPipelineDesc& desc)
{
    for (const auto& entry : entries)
    {
        if (entry.colorFormat == desc.colorFormat && entry.depthFormat == desc.depthFormat)
            return entry.pso ? &entry : nullptr;
    }

    FullscreenPipelineEntry entry{};
    entry.colorFormat = desc.colorFormat;
    entry.depthFormat = desc.depthFormat;
    entry.pso = CreateFullscreenPipeline(device, desc);
    if (entry.pso)
        entry.pso->CreateShaderResourceBinding(&entry.srb, true);
    if (!entry.srb)
        entry.pso.Release();
    entries.push_back(std::move(entry));
    return entries.back().pso ? &entries.back() : nullptr;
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

// ─── Passes ──────────────────────────────────────────────────────────

void RenderShadowPass(Impl& impl,
                      Diligent::IDeviceContext* ctx,
                      const DrawList& list,
                      std::uint64_t frameSerial)
{
    SAGA_PROFILE_BLOCK("Render::ShadowPass");
    const GpuPassTiming timing(impl, "Shadow");
    using namespace Diligent;
    auto& shadow = impl.shadow;
    auto& diag = impl.currentFrameDiagnostics;

    ctx->SetRenderTargets(0, nullptr, shadow.dsv, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
    Viewport vp{0.0f, 0.0f, static_cast<float>(shadow.width),
                static_cast<float>(shadow.height), 0.0f, 1.0f};
    ctx->SetViewports(1, &vp, shadow.width, shadow.height);
    Rect scissor{0, 0, static_cast<Int32>(shadow.width), static_cast<Int32>(shadow.height)};
    ctx->SetScissorRects(1, &scissor, shadow.width, shadow.height);
    ctx->ClearDepthStencil(shadow.dsv, CLEAR_DEPTH_FLAG, 1.0f, 0,
                           RESOURCE_STATE_TRANSITION_MODE_TRANSITION);

    const ScenePipeline* lastPipeline = nullptr;
    for (const auto& record : list.opaque)
    {
        const MaterialGPU& mat = *record.material;
        if (!mat.castsShadows)
            continue;

        ScenePipelineKey key{};
        key.pass        = ScenePass::ShadowDepth;
        key.skinned     = record.skinned;
        key.cullMode    = static_cast<std::uint8_t>(
            mat.cullMode == MaterialCullMode::None ? MaterialCullMode::None
                                                   : MaterialCullMode::Back);
        key.renderQueue = static_cast<std::uint8_t>(mat.renderQueue);
        key.depthFormat = shadow.format;
        const ScenePipeline* pipeline = FindOrCreateScenePipeline(
            impl.scenePipelines, *impl.runtime->Device(), impl.shaders.View(),
            impl.ConstantBuffers(), key);
        if (!pipeline)
            continue;

        WriteObjectConstants(impl, ctx, record, false);
        if (record.skinned)
            WriteBonePalette(impl, ctx, *record.item);

        const bool alphaTest = mat.renderQueue == MaterialRenderQueue::AlphaTest;
        if (alphaTest)
        {
            if (auto* var = pipeline->sharedSrb->GetVariableByName(SHADER_TYPE_PIXEL, "g_Albedo"))
            {
                auto* albedo = ResolveTexture(impl, mat.albedoTex, frameSerial);
                var->Set(albedo ? albedo : WhiteTexture(impl, frameSerial));
            }
        }
        if (pipeline != lastPipeline)
            ctx->SetPipelineState(pipeline->pso);
        if (pipeline != lastPipeline || alphaTest)
            ctx->CommitShaderResources(pipeline->sharedSrb,
                                       RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
        lastPipeline = pipeline;

        bool indexed = false;
        if (DrawMesh(impl, ctx, *record.mesh, frameSerial, indexed))
            ++diag.shadowPassDrawCalls;
    }
    ++diag.shadowPassExecuted;
}

struct SceneTarget
{
    Diligent::TEXTURE_FORMAT colorFormat = Diligent::TEX_FORMAT_UNKNOWN;
    Diligent::TEXTURE_FORMAT depthFormat = Diligent::TEX_FORMAT_UNKNOWN;
    bool hdr = false;
};

/// Resolves the binding of `record`'s variant, creating the skinned one on
/// first use. Returns an invalid view when the draw cannot be bound.
DiligentRuntime::NativeShaderBindingView ResolveBinding(
    Impl& impl,
    DrawRecord& record,
    const ScenePipeline& pipeline,
    SceneBindingVariables*& vars)
{
    MaterialGPU& mat = *record.material;
    if (record.skinned)
    {
        if (!mat.skinnedBinding.IsValid())
        {
            mat.skinnedBinding = impl.runtime->CreateMaterialBinding(*pipeline.pso);
            mat.skinnedBindingVars = LookupSceneBindingVariables(
                impl.runtime->ResolveMaterialBinding(mat.skinnedBinding).srb);
        }
        vars = &mat.skinnedBindingVars;
        return impl.runtime->ResolveMaterialBinding(mat.skinnedBinding);
    }
    vars = &mat.bindingVars;
    return impl.runtime->ResolveMaterialBinding(mat.binding);
}

void DrawSceneRecords(Impl& impl,
                      Diligent::IDeviceContext* ctx,
                      std::vector<DrawRecord>& records,
                      const SceneTarget& target,
                      bool shadowActive,
                      std::uint64_t frameSerial)
{
    using namespace Diligent;
    auto& diag = impl.currentFrameDiagnostics;
    IPipelineState* lastPso = nullptr;

    for (auto& record : records)
    {
        MaterialGPU& mat = *record.material;
        ++diag.submittedDrawItems;

        ScenePipelineKey key{};
        key.pass        = ScenePass::Main;
        key.skinned     = record.skinned;
        key.cullMode    = static_cast<std::uint8_t>(mat.cullMode);
        key.renderQueue = static_cast<std::uint8_t>(mat.renderQueue);
        key.writesDepth = mat.writesDepth;
        key.colorFormat = target.colorFormat;
        key.depthFormat = target.depthFormat;
        const ScenePipeline* pipeline = FindOrCreateScenePipeline(
            impl.scenePipelines, *impl.runtime->Device(), impl.shaders.View(),
            impl.ConstantBuffers(), key);
        if (!pipeline)
        {
            ++diag.rejectedDrawItems;
            continue;
        }

        SceneBindingVariables* vars = nullptr;
        const auto binding = ResolveBinding(impl, record, *pipeline, vars);
        if (!binding.IsValid())
        {
            ++diag.rejectedDrawItems;
            continue;
        }

        const bool sampleShadows = shadowActive && IsLit(mat.shadingModel) &&
                                   mat.receivesShadows && impl.shadow.srv;
        if (sampleShadows)
            ++diag.shadowSamplingEnabled;
        WriteObjectConstants(impl, ctx, record, sampleShadows);
        if (record.skinned)
            WriteBonePalette(impl, ctx, *record.item);

        ITextureView* white = WhiteTexture(impl, frameSerial);
        auto bind = [&](IShaderResourceVariable* var, TextureHandle handle)
        {
            if (!var)
                return;
            ITextureView* view = ResolveTexture(impl, handle, frameSerial);
            var->Set(view ? view : white);
        };
        bind(vars->albedo, mat.albedoTex);
        bind(vars->normal, mat.normalTex);
        bind(vars->mra, mat.mraTex);
        bind(vars->emissive, mat.emissiveTex);
        if (vars->shadow)
        {
            ITextureView* shadowView = impl.shadow.srv ? impl.shadow.srv.RawPtr()
                                                       : impl.shadowFallback.srv.RawPtr();
            vars->shadow->Set(shadowView ? shadowView : white);
        }

        if (pipeline->pso.RawPtr() != lastPso)
        {
            ctx->SetPipelineState(pipeline->pso);
            lastPso = pipeline->pso.RawPtr();
        }
        ctx->CommitShaderResources(binding.srb, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);

        bool indexed = false;
        if (!DrawMesh(impl, ctx, *record.mesh, frameSerial, indexed))
        {
            ++diag.rejectedDrawItems;
            continue;
        }
        if (indexed)
        {
            ++diag.indexedDrawCalls;
            diag.lastIndexedIndexCount = record.mesh->indexCount;
        }
        else
        {
            ++diag.nonIndexedDrawCalls;
        }
        ++diag.mainPassDrawCalls;
        if (IsTransparentQueue(mat.renderQueue))
            ++diag.transparentDrawCalls;
    }
}

void RenderSky(Impl& impl, Diligent::IDeviceContext* ctx, const SceneTarget& target)
{
    SAGA_PROFILE_BLOCK("Render::SkyPass");
    const GpuPassTiming timing(impl, "Sky");
    const FullscreenConstantBinding constants[] = {{"FrameCB", impl.frameCB.RawPtr()}};
    FullscreenPipelineDesc desc{};
    desc.name          = "SkyPSO";
    desc.vs            = impl.shaders.fullscreenVS;
    desc.ps            = impl.shaders.skyPS;
    desc.colorFormat   = target.colorFormat;
    desc.depthFormat   = target.depthFormat;
    desc.depthTest     = true;
    desc.constants     = constants;
    desc.constantCount = 1;
    const auto* entry = FindOrCreateFullscreen(
        impl.skyPipelines, *impl.runtime->Device(), desc);
    if (!entry)
        return;

    ctx->SetPipelineState(entry->pso);
    ctx->CommitShaderResources(entry->srb, Diligent::RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
    Diligent::DrawAttribs draw{3, Diligent::DRAW_FLAG_NONE};
    ctx->Draw(draw);
    ++impl.currentFrameDiagnostics.skyPassExecuted;
}

/// Runs the passes that already moved into the render graph, after the
/// native passes above have drawn the scene.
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

    DrawList list = BuildDrawList(impl, camera, view);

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

    WriteFrameConstants(impl, ctx, camera, lighting, env, setup);
    if (!impl.shadow.srv)
        (void)EnsureShadowFallback(impl, ctx);

    // ── Passes ──────────────────────────────────────────────────────
    if (shadowActive)
    {
        RenderShadowPass(impl, ctx, list, frameSerial);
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
        RenderSky(impl, ctx, target);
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
