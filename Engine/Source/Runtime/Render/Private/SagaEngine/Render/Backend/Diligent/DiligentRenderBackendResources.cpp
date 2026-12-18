// SPDX-License-Identifier: MPL-2.0
/// @file DiligentRenderBackendResources.cpp
/// @brief Mesh, material, and texture resource upload for DiligentRenderBackend,
///        plus the fallback depth map bound when no shadow map exists.

#include "SagaEngine/Render/Backend/Diligent/DiligentRenderBackendPrivate.h"

namespace SagaEngine::Render::Backend
{

World::MeshId DiligentRenderBackend::CreateMesh(const MeshAsset& asset)
{
    if (!m_Impl->runtime->IsInitialized() || !m_Impl->runtime->Device()) return World::MeshId::kInvalid;
    if (asset.lodCount == 0) return World::MeshId::kInvalid;

    const auto& lod = asset.lods[0];
    if (lod.vertices.empty()) return World::MeshId::kInvalid;

    MeshGPU gpu{};
    gpu.vertexStride = static_cast<Diligent::Uint32>(sizeof(MeshVertex));
    gpu.vertexCount  = static_cast<Diligent::Uint32>(lod.vertices.size());

    // VB
    {
        Gfx::BufferDesc vbDesc;
        vbDesc.debugName = "MeshVB";
        vbDesc.sizeBytes =
            static_cast<std::uint64_t>(gpu.vertexCount) * gpu.vertexStride;
        vbDesc.usage = Gfx::BufferUsage::Vertex;

        const Gfx::GraphicsDataView vbData{
            lod.vertices.data(),
            vbDesc.sizeBytes,
            0u,
            0u,
        };

        gpu.vertexBuffer =
            m_Impl->runtime->NativeResources().CreateStandaloneBuffer(vbDesc, vbData);
        if (!gpu.vertexBuffer.IsValid())
        {
            LOG_CAT_ERROR(Render, "CreateMesh: VB creation failed");
            return World::MeshId::kInvalid;
        }
    }

    // IB
    if (!lod.indices.empty())
    {
        gpu.indexCount = static_cast<Diligent::Uint32>(lod.indices.size());

        Gfx::BufferDesc ibDesc;
        ibDesc.debugName = "MeshIB";
        ibDesc.sizeBytes =
            static_cast<std::uint64_t>(gpu.indexCount) * sizeof(std::uint32_t);
        ibDesc.usage = Gfx::BufferUsage::Index;

        const Gfx::GraphicsDataView ibData{
            lod.indices.data(),
            ibDesc.sizeBytes,
            0u,
            0u,
        };

        gpu.indexBuffer =
            m_Impl->runtime->NativeResources().CreateStandaloneBuffer(ibDesc, ibData);
        if (!gpu.indexBuffer.IsValid())
        {
            LOG_CAT_ERROR(Render, "CreateMesh: IB creation failed");
            m_Impl->runtime->NativeResources().DestroyBuffer(gpu.vertexBuffer);
            return World::MeshId::kInvalid;
        }
    }

    auto id = static_cast<World::MeshId>(m_Impl->nextMeshId++);
    m_Impl->meshCache[id] = std::move(gpu);
    return id;
}

World::MaterialId DiligentRenderBackend::CreateMaterial(const MaterialRuntime& runtime)
{
    if (!m_Impl->runtime->IsInitialized() || !m_Impl->runtime->Device() ||
        !m_Impl->runtime->SwapChain())
    {
        return World::MaterialId::kInvalid;
    }

    // The binding is created from the back-buffer variant; every other
    // variant (HDR target, other cull modes) shares the same resource
    // layout, so the binding stays compatible with all of them.
    const auto& scDesc = m_Impl->runtime->SwapChain()->GetDesc();
    ScenePipelineKey key{};
    key.pass        = ScenePass::Main;
    key.skinned     = false;
    key.cullMode    = static_cast<std::uint8_t>(runtime.cullMode);
    key.renderQueue = static_cast<std::uint8_t>(runtime.renderQueue);
    key.writesDepth = runtime.writesDepth;
    key.colorFormat = scDesc.ColorBufferFormat;
    key.depthFormat = scDesc.DepthBufferFormat;

    const ScenePipeline* pipeline = FindOrCreateScenePipeline(
        m_Impl->scenePipelines, *m_Impl->runtime->Device(),
        m_Impl->shaders.View(), m_Impl->ConstantBuffers(), key);
    if (!pipeline) return World::MaterialId::kInvalid;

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

    gpu.binding = m_Impl->runtime->CreateMaterialBinding(*pipeline->pso);
    if (!gpu.binding.IsValid())
    {
        LOG_CAT_ERROR(Render, "CreateMaterial: SRB creation failed");
        return World::MaterialId::kInvalid;
    }
    gpu.bindingVars = LookupSceneBindingVariables(
        m_Impl->runtime->ResolveMaterialBinding(gpu.binding).srb);

    auto id = static_cast<World::MaterialId>(m_Impl->nextMaterialId++);
    m_Impl->materialCache[id] = std::move(gpu);
    return id;
}

void DiligentRenderBackend::DestroyMesh(World::MeshId id)
{
    auto it = m_Impl->meshCache.find(id);
    if (it != m_Impl->meshCache.end())
    {
        m_Impl->runtime->NativeResources().DestroyBuffer(it->second.vertexBuffer);
        m_Impl->runtime->NativeResources().DestroyBuffer(it->second.indexBuffer);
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

    m_Impl->runtime->DestroyMaterialBinding(it->second.binding);
    m_Impl->runtime->DestroyMaterialBinding(it->second.skinnedBinding);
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
    if (!m_Impl->runtime->IsInitialized() || !m_Impl->runtime->Device() || !desc.rgba)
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
    gpu.texture =
        m_Impl->runtime->NativeResources().CreateStandaloneTexture(texDesc, texData);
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
        m_Impl->runtime->NativeResources().DestroyTexture(it->second.texture);
        m_Impl->textureCache.erase(it);
    }
}

// ─── Shadow map ──────────────────────────────────────────────────────

bool EnsureShadowMap(DiligentBackendState& impl, std::uint32_t resolution)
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
        LOG_CAT_ERROR(Render, "Render: failed to create directional shadow map");
        return false;
    }

    shadow.dsv = shadow.texture->GetDefaultView(TEXTURE_VIEW_DEPTH_STENCIL);
    shadow.srv = shadow.texture->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE);
    if (!shadow.dsv || !shadow.srv)
    {
        LOG_CAT_ERROR(Render, "Render: failed to create directional shadow views");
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

// ─── Shadow fallback ─────────────────────────────────────────────────

bool EnsureShadowFallback(DiligentBackendState& impl, Diligent::IDeviceContext* ctx)
{
    using namespace Diligent;
    auto& fallback = impl.shadowFallback;
    if (fallback.srv)
        return true;

    TextureDesc texDesc;
    texDesc.Name = "DirectionalShadowFallback";
    texDesc.Type = RESOURCE_DIM_TEX_2D;
    texDesc.Width = 1;
    texDesc.Height = 1;
    texDesc.MipLevels = 1;
    texDesc.Format = TEX_FORMAT_D32_FLOAT;
    texDesc.BindFlags = BIND_DEPTH_STENCIL | BIND_SHADER_RESOURCE;
    texDesc.Usage = USAGE_DEFAULT;
    impl.runtime->Device()->CreateTexture(texDesc, nullptr, &fallback.texture);
    if (!fallback.texture)
    {
        LOG_CAT_ERROR(Render, "Render: failed to create shadow fallback depth map");
        return false;
    }

    ITextureView* dsv = fallback.texture->GetDefaultView(TEXTURE_VIEW_DEPTH_STENCIL);
    ITextureView* srv = fallback.texture->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE);
    if (!dsv || !srv)
    {
        LOG_CAT_ERROR(Render, "Render: failed to create shadow fallback views");
        fallback = {};
        return false;
    }
    // Far plane everywhere: any comparison against it reads as lit.
    ctx->ClearDepthStencil(
        dsv, CLEAR_DEPTH_FLAG, 1.0f, 0, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
    fallback.srv = srv;
    return true;
}

// ─── Frame lifecycle ─────────────────────────────────────────────────

void ReleaseHdrTarget(DiligentBackendState& impl) noexcept
{
    auto& target = impl.hdrTarget;
    ForgetToneMapInput(impl);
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
