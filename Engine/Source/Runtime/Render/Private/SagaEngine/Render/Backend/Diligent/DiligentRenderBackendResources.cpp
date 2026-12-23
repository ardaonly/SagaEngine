// SPDX-License-Identifier: MPL-2.0
/// @file DiligentRenderBackendResources.cpp
/// @brief Mesh, material, and texture resource upload for DiligentRenderBackend,
///        plus the fallback depth map bound when no shadow map exists.

#include "SagaEngine/Render/Backend/Diligent/DiligentRenderBackendPrivate.h"

#include <algorithm>
#include <cmath>

namespace SagaEngine::Render::Backend
{

namespace
{

void DestroyMeshBuffers(GfxDiligent::DiligentGraphicsBackend& graphics, MeshGPU& mesh)
{
    for (std::uint8_t level = 0; level < mesh.lodCount; ++level)
    {
        auto& lod = mesh.lods[level];
        if (lod.vertexBuffer.IsValid())
            graphics.DestroyBuffer(lod.vertexBuffer);
        if (lod.indexBuffer.IsValid())
            graphics.DestroyBuffer(lod.indexBuffer);
        lod = {};
    }
    mesh.lodCount = 0;
}

[[nodiscard]] bool UploadLod(GfxDiligent::DiligentGraphicsBackend& graphics,
                             const MeshLod& source,
                             Diligent::Uint32 stride,
                             MeshLodGPU& lod)
{
    lod.vertexCount = static_cast<Diligent::Uint32>(source.vertices.size());
    Gfx::BufferDesc vbDesc;
    vbDesc.debugName = "MeshVB";
    vbDesc.sizeBytes = static_cast<std::uint64_t>(lod.vertexCount) * stride;
    vbDesc.usage = Gfx::BufferUsage::Vertex;
    const Gfx::GraphicsDataView vbData{source.vertices.data(), vbDesc.sizeBytes, 0u, 0u};
    lod.vertexBuffer = graphics.CreateBuffer(vbDesc, vbData);
    if (!lod.vertexBuffer.IsValid())
        return false;

    if (!source.indices.empty())
    {
        lod.indexCount = static_cast<Diligent::Uint32>(source.indices.size());
        Gfx::BufferDesc ibDesc;
        ibDesc.debugName = "MeshIB";
        ibDesc.sizeBytes = static_cast<std::uint64_t>(lod.indexCount) * sizeof(std::uint32_t);
        ibDesc.usage = Gfx::BufferUsage::Index;
        const Gfx::GraphicsDataView ibData{source.indices.data(), ibDesc.sizeBytes, 0u, 0u};
        lod.indexBuffer = graphics.CreateBuffer(ibDesc, ibData);
        if (!lod.indexBuffer.IsValid())
        {
            graphics.DestroyBuffer(lod.vertexBuffer);
            lod = {};
            return false;
        }
    }
    return true;
}

} // namespace

World::MeshId DiligentRenderBackend::CreateMesh(const MeshAsset& asset)
{
    if (!m_Impl->runtime->IsInitialized() || !m_Impl->runtime->Device() || !m_Impl->graphics)
        return World::MeshId::kInvalid;
    if (asset.lodCount == 0) return World::MeshId::kInvalid;

    const auto& first = asset.lods[0];
    if (first.vertices.empty())
        return World::MeshId::kInvalid;

    MeshGPU gpu{};
    gpu.vertexStride = static_cast<Diligent::Uint32>(sizeof(MeshVertex));

    // Bounds of the first LOD, so draws can be culled per view and casters
    // per cascade.
    {
        MeshVec3 lo = first.vertices.front().position;
        MeshVec3 hi = lo;
        for (const auto& vertex : first.vertices)
        {
            lo = {std::min(lo.x, vertex.position.x), std::min(lo.y, vertex.position.y),
                  std::min(lo.z, vertex.position.z)};
            hi = {std::max(hi.x, vertex.position.x), std::max(hi.y, vertex.position.y),
                  std::max(hi.z, vertex.position.z)};
        }
        gpu.bounds.centre = {(lo.x + hi.x) * 0.5f, (lo.y + hi.y) * 0.5f, (lo.z + hi.z) * 0.5f};
        gpu.bounds.halfExtents = {(hi.x - lo.x) * 0.5f, (hi.y - lo.y) * 0.5f, (hi.z - lo.z) * 0.5f};
        gpu.hasBounds = std::isfinite(lo.x + lo.y + lo.z + hi.x + hi.y + hi.z);
    }

    // The levels after the first are kept while each has vertices and starts
    // further out than the one before; the rest are dropped.
    const auto count = std::min<std::uint32_t>(asset.lodCount, kMeshMaxLods);
    for (std::uint32_t level = 0; level < count; ++level)
    {
        const auto& source = asset.lods[level];
        if (level > 0u)
        {
            const float previous = gpu.lods[level - 1u].distance;
            if (source.vertices.empty() || !std::isfinite(source.screenDistanceThreshold) ||
                !(source.screenDistanceThreshold > previous))
            {
                LOG_CAT_WARN(Render,
                             "CreateMesh: '%s' keeps %u of %u LODs; LOD %u has no vertices "
                             "or does not start further out",
                             asset.debugName.c_str(),
                             level,
                             count,
                             level);
                break;
            }
        }
        auto& lod = gpu.lods[level];
        if (!UploadLod(*m_Impl->graphics, source, gpu.vertexStride, lod))
        {
            if (level == 0u)
            {
                LOG_CAT_ERROR(Render, "CreateMesh: buffer creation failed");
                return World::MeshId::kInvalid;
            }
            LOG_CAT_WARN(Render, "CreateMesh: buffers for LOD %u failed; it is left out", level);
            break;
        }
        lod.distance = level == 0u ? 0.0f : source.screenDistanceThreshold;
        gpu.lodCount = static_cast<std::uint8_t>(level + 1u);
    }

    auto id = static_cast<World::MeshId>(m_Impl->nextMeshId++);
    m_Impl->meshCache[id] = std::move(gpu);
    return id;
}

World::MaterialId DiligentRenderBackend::CreateMaterial(const MaterialRuntime& runtime)
{
    if (!m_Impl->runtime->IsInitialized() || !m_Impl->runtime->Device() ||
        !m_Impl->runtime->SwapChain() || !m_Impl->graphics)
    {
        return World::MaterialId::kInvalid;
    }

    // The binding sets come on first draw, when the textures the material
    // reads are known.
    auto texture = [&](MaterialTextureSlot slot)
    {
        return runtime.textures[static_cast<std::size_t>(slot)];
    };

    MaterialGPU gpu{};
    gpu.renderQueue     = runtime.renderQueue;
    gpu.cullMode        = runtime.cullMode;
    gpu.shadingModel    = runtime.shadingModel;
    gpu.writesDepth     = runtime.writesDepth;
    gpu.receivesShadows = runtime.receivesShadows;
    gpu.castsShadows    = runtime.castsShadows;
    gpu.receivesDecals = runtime.receivesDecals;
    gpu.alphaCutoff     = runtime.alphaTestThreshold;
    gpu.albedoTex       = texture(MaterialTextureSlot::Albedo);
    gpu.normalTex       = texture(MaterialTextureSlot::Normal);
    gpu.mraTex          = texture(MaterialTextureSlot::MRA);
    gpu.emissiveTex     = texture(MaterialTextureSlot::Emissive);
    gpu.baseColor       = runtime.baseColor;
    gpu.emissive        = runtime.emissive;
    gpu.metallic        = runtime.metallic;
    gpu.roughness       = runtime.roughness;
    gpu.normalScale     = runtime.normalScale;
    const auto unit = [](float value, float fallback) {
        return std::isfinite(value) ? std::clamp(value, 0.0f, 1.0f) : fallback;
    };
    gpu.clearCoat = unit(runtime.clearCoat, 0.0f);
    gpu.clearCoatRoughness = unit(runtime.clearCoatRoughness, 0.1f);

    auto id = static_cast<World::MaterialId>(m_Impl->nextMaterialId++);
    m_Impl->materialCache[id] = std::move(gpu);
    return id;
}

void DiligentRenderBackend::DestroyMesh(World::MeshId id)
{
    auto it = m_Impl->meshCache.find(id);
    if (it != m_Impl->meshCache.end())
    {
        if (m_Impl->graphics)
            DestroyMeshBuffers(*m_Impl->graphics, it->second);
        m_Impl->meshCache.erase(it);
    }
}

void DiligentRenderBackend::DestroyMaterial(World::MaterialId id)
{
    auto it = m_Impl->materialCache.find(id);
    if (it == m_Impl->materialCache.end())
    {
        return;
    }

    ForgetSceneMaterial(*m_Impl, it->second);
    m_Impl->materialCache.erase(it);
}

// ─── Texture upload ─────────────────────────────────────────────────

TextureHandle DiligentRenderBackend::CreateTexture(uint32_t width, uint32_t height,
                                                    const uint8_t* rgba)
{
    TextureUploadDesc desc{};
    desc.width = width;
    desc.height = height;
    desc.rgba = rgba;
    desc.colorSpace = TextureColorSpace::Linear;
    desc.generateMips = false;
    return UploadTexture(desc);
}

TextureHandle DiligentRenderBackend::UploadTexture(const TextureUploadDesc& desc)
{
    if (!m_Impl->runtime->IsInitialized() || !m_Impl->runtime->Device() ||
        !m_Impl->graphics || !desc.rgba)
        return TextureHandle::kInvalid;
    if (desc.width == 0 || desc.height == 0)
        return TextureHandle::kInvalid;

    Gfx::TextureDesc texDesc;
    texDesc.debugName = "UserTexture";
    texDesc.width = desc.width;
    texDesc.height = desc.height;
    texDesc.format = desc.colorSpace == TextureColorSpace::Srgb
        ? Gfx::ResourceFormat::Rgba8UnormSrgb
        : Gfx::ResourceFormat::Rgba8Unorm;
    // The resource owner derives every level below 0 from the uploaded pixels.
    texDesc.mipLevels = desc.generateMips
        ? static_cast<std::uint16_t>(FullMipChainLength(desc.width, desc.height))
        : 1u;

    const Gfx::GraphicsDataView texData{
        desc.rgba,
        static_cast<std::uint64_t>(desc.width) * desc.height * 4u,
        desc.width * 4u,
        0u,
    };

    TextureGPU gpu{};
    gpu.texture = m_Impl->graphics->CreateTexture(texDesc, texData);
    if (!gpu.texture.IsValid())
    {
        LOG_CAT_ERROR(Render, "CreateTexture: texture creation failed");
        return TextureHandle::kInvalid;
    }

    auto handle = static_cast<TextureHandle>(m_Impl->nextTextureId++);
    m_Impl->textureCache[handle] = std::move(gpu);
    return handle;
}

void DiligentRenderBackend::DestroyTexture(TextureHandle tex)
{
    auto it = m_Impl->textureCache.find(tex);
    if (it != m_Impl->textureCache.end())
    {
        ForgetShadowAlbedo(*m_Impl, it->second.texture);
        ForgetDepthPrepassAlbedo(*m_Impl, it->second.texture);
        ForgetParticleTexture(*m_Impl, it->second.texture);
        ForgetDecalTexture(*m_Impl, tex);
        if (m_Impl->graphics)
            m_Impl->graphics->DestroyTexture(it->second.texture);
        m_Impl->textureCache.erase(it);
    }
}

// ─── Shadow map ──────────────────────────────────────────────────────

bool EnsureShadowMap(DiligentBackendState& impl, std::uint32_t resolution, std::uint32_t cascades)
{
    auto& shadow = impl.shadow;
    if (shadow.texture.IsValid() && shadow.width == resolution && shadow.height == resolution &&
        shadow.cascades == cascades)
        return true;
    if (!impl.graphics)
        return false;

    auto& diag = impl.currentFrameDiagnostics;
    if (shadow.texture.IsValid())
    {
        ++shadow.recreationCount;
        ++diag.shadowResourceRecreationCount;
        impl.graphics->DestroyTexture(shadow.texture);
        shadow.texture = {};
        shadow.width = 0;
        shadow.height = 0;
        shadow.cascades = 0;
    }

    // Made on the graphics adapter: the shadow pass writes each cascade's
    // layer as a render graph pass, and the scene passes sample them.
    Gfx::TextureDesc desc;
    desc.debugName = "DirectionalShadowMap";
    desc.width = resolution;
    desc.height = resolution;
    desc.arrayLayers = static_cast<std::uint16_t>(cascades);
    desc.dimension = Gfx::TextureDimension::Texture2DArray;
    desc.format = Gfx::ResourceFormat::Depth32Float;
    desc.usage = Gfx::TextureUsageFlags::DepthStencil | Gfx::TextureUsageFlags::Sampled;
    shadow.texture = impl.graphics->CreateTexture(desc);
    if (!shadow.texture.IsValid())
    {
        LOG_CAT_ERROR(Render, "Render: failed to create directional shadow map");
        return false;
    }

    shadow.width  = resolution;
    shadow.height = resolution;
    shadow.cascades = cascades;
    ++shadow.creationCount;
    ++diag.shadowResourceCreationCount;
    return true;
}

void DestroyShadowMap(DiligentBackendState& impl) noexcept
{
    if (impl.graphics && impl.shadow.texture.IsValid())
        impl.graphics->DestroyTexture(impl.shadow.texture);
    impl.shadow = {};
}

// ─── Frame lifecycle ─────────────────────────────────────────────────

void ReleaseHdrTarget(DiligentBackendState& impl) noexcept
{
    auto& target = impl.hdrTarget;
    ForgetToneMapInput(impl);
    // GTAO, contact shadows, temporal anti-aliasing, motion blur, bloom and
    // the exposure histogram follow the scene's size and read it.
    DestroyAmbientOcclusionResources(impl, false);
    DestroyContactShadowResources(impl, false);
    DestroyTemporalAAResources(impl, false);
    DestroyMotionBlurResources(impl, false);
    DestroyBloomResources(impl, false);
    DestroyAutoExposureResources(impl, false);
    DestroyScreenSpaceReflectionResources(impl, false);
    ReleaseReflectionInputs(impl);
    if (impl.graphics)
    {
        if (target.color.IsValid())
            impl.graphics->DestroyTexture(target.color);
        if (target.depth.IsValid())
            impl.graphics->DestroyTexture(target.depth);
    }
    target = {};
}

} // namespace SagaEngine::Render::Backend
