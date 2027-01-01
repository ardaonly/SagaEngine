// SPDX-License-Identifier: MPL-2.0
/// @file DiligentNativeResourceLifetime.cpp
/// @brief Destroying, marking, retiring and resolving native Diligent
///        resources.

#include "SagaEngine/Render/Backend/Diligent/DiligentNativeResourceOwner.h"
#include "SagaEngine/Render/Backend/Diligent/DiligentNativeResourceOwnerImpl.h"

#include "SagaEngine/Render/Backend/Diligent/DiligentNativeTextureFactory.h"
#include "SagaEngine/Render/Backend/Diligent/DiligentPipelineResourceLayout.h"

#include "RefCntAutoPtr.hpp"
#include "RenderDevice.h"
#include "Buffer.h"
#include "Texture.h"
#include "Sampler.h"
#include "Shader.h"
#include "PipelineState.h"

#include <algorithm>
#include <cstring>
#include <limits>
#include <vector>
namespace SagaEngine::Render::Backend
{
using namespace DiligentNativeResourceDetail;

namespace Gfx = ::SagaEngine::Graphics;

void DiligentNativeResourceOwner::DestroyBuffer(
    DiligentNativeBufferToken token) noexcept
{
    if (auto* slot = m_Impl->Find(m_Impl->buffers, token))
    {
        slot->live = false;
        slot->pendingDestroy = true;
        slot->retireSerial = slot->lastUseSerial;
    }
}

void DiligentNativeResourceOwner::DestroyTexture(
    DiligentNativeTextureToken token) noexcept
{
    if (auto* slot = m_Impl->Find(m_Impl->textures, token))
    {
        slot->live = false;
        slot->pendingDestroy = true;
        slot->retireSerial = slot->lastUseSerial;
    }
}

void DiligentNativeResourceOwner::DestroySampler(
    DiligentNativeSamplerToken token) noexcept
{
    if (auto* slot = m_Impl->Find(m_Impl->samplers, token))
    {
        slot->live = false;
        slot->pendingDestroy = true;
        slot->retireSerial = slot->lastUseSerial;
    }
}

void DiligentNativeResourceOwner::DestroyShader(
    DiligentNativeShaderToken token) noexcept
{
    if (auto* slot = m_Impl->Find(m_Impl->shaders, token))
    {
        slot->live = false;
        slot->pendingDestroy = true;
        slot->retireSerial = slot->lastUseSerial;
    }
}

void DiligentNativeResourceOwner::DestroyPipeline(
    DiligentNativePipelineToken token) noexcept
{
    if (auto* slot = m_Impl->Find(m_Impl->pipelines, token))
    {
        slot->live = false;
        slot->pendingDestroy = true;
        slot->retireSerial = slot->lastUseSerial;
    }
}

void DiligentNativeResourceOwner::DestroyBuffer(
    Gfx::BufferHandle handle) noexcept
{
    if (auto* slot = m_Impl->Find(m_Impl->buffers, handle))
    {
        slot->live = false;
        slot->pendingDestroy = true;
        slot->retireSerial = slot->lastUseSerial;
    }
}

void DiligentNativeResourceOwner::DestroyTexture(
    Gfx::TextureHandle handle) noexcept
{
    if (auto* slot = m_Impl->Find(m_Impl->textures, handle))
    {
        slot->live = false;
        slot->pendingDestroy = true;
        slot->retireSerial = slot->lastUseSerial;
    }
}

void DiligentNativeResourceOwner::DestroySampler(
    Gfx::SamplerHandle handle) noexcept
{
    if (auto* slot = m_Impl->Find(m_Impl->samplers, handle))
    {
        slot->live = false;
        slot->pendingDestroy = true;
        slot->retireSerial = slot->lastUseSerial;
    }
}

void DiligentNativeResourceOwner::DestroyShader(
    Gfx::ShaderHandle handle) noexcept
{
    if (auto* slot = m_Impl->Find(m_Impl->shaders, handle))
    {
        slot->live = false;
        slot->pendingDestroy = true;
        slot->retireSerial = slot->lastUseSerial;
    }
}

void DiligentNativeResourceOwner::DestroyPipeline(
    Gfx::PipelineHandle handle) noexcept
{
    if (auto* slot = m_Impl->Find(m_Impl->pipelines, handle))
    {
        slot->live = false;
        slot->pendingDestroy = true;
        slot->retireSerial = slot->lastUseSerial;
    }
}

void DiligentNativeResourceOwner::MarkBufferUsed(
    Gfx::BufferHandle handle,
    std::uint64_t serial) noexcept
{
    m_Impl->MarkUsed(m_Impl->buffers, handle, serial);
}

void DiligentNativeResourceOwner::MarkTextureUsed(
    Gfx::TextureHandle handle,
    std::uint64_t serial) noexcept
{
    m_Impl->MarkUsed(m_Impl->textures, handle, serial);
}

void DiligentNativeResourceOwner::MarkSamplerUsed(
    Gfx::SamplerHandle handle,
    std::uint64_t serial) noexcept
{
    m_Impl->MarkUsed(m_Impl->samplers, handle, serial);
}

void DiligentNativeResourceOwner::MarkShaderUsed(
    Gfx::ShaderHandle handle,
    std::uint64_t serial) noexcept
{
    m_Impl->MarkUsed(m_Impl->shaders, handle, serial);
}

void DiligentNativeResourceOwner::MarkPipelineUsed(
    Gfx::PipelineHandle handle,
    std::uint64_t serial) noexcept
{
    m_Impl->MarkUsed(m_Impl->pipelines, handle, serial);
}

void DiligentNativeResourceOwner::MarkBufferUsed(
    DiligentNativeBufferToken token,
    std::uint64_t serial) noexcept
{
    m_Impl->MarkUsed(m_Impl->buffers, token, serial);
}

void DiligentNativeResourceOwner::MarkTextureUsed(
    DiligentNativeTextureToken token,
    std::uint64_t serial) noexcept
{
    m_Impl->MarkUsed(m_Impl->textures, token, serial);
}

void DiligentNativeResourceOwner::MarkSamplerUsed(
    DiligentNativeSamplerToken token,
    std::uint64_t serial) noexcept
{
    m_Impl->MarkUsed(m_Impl->samplers, token, serial);
}

void DiligentNativeResourceOwner::MarkShaderUsed(
    DiligentNativeShaderToken token,
    std::uint64_t serial) noexcept
{
    m_Impl->MarkUsed(m_Impl->shaders, token, serial);
}

void DiligentNativeResourceOwner::MarkPipelineUsed(
    DiligentNativePipelineToken token,
    std::uint64_t serial) noexcept
{
    m_Impl->MarkUsed(m_Impl->pipelines, token, serial);
}

void DiligentNativeResourceOwner::RetireCompleted(
    std::uint64_t completedSerial) noexcept
{
    m_Impl->RetireSlots(m_Impl->pipelines, completedSerial);
    m_Impl->RetireSlots(m_Impl->shaders, completedSerial);
    m_Impl->RetireSlots(m_Impl->samplers, completedSerial);
    m_Impl->RetireSlots(m_Impl->textures, completedSerial);
    m_Impl->RetireSlots(m_Impl->buffers, completedSerial);
}

Diligent::IBuffer* DiligentNativeResourceOwner::ResolveBuffer(
    Gfx::BufferHandle handle) const noexcept
{
    const auto* slot = m_Impl->Find(m_Impl->buffers, handle);
    return slot ? slot->payload.buffer.RawPtr() : nullptr;
}

Diligent::ITexture* DiligentNativeResourceOwner::ResolveTexture(
    Gfx::TextureHandle handle) const noexcept
{
    const auto* slot = m_Impl->Find(m_Impl->textures, handle);
    return slot ? slot->payload.texture.RawPtr() : nullptr;
}

Diligent::ITextureView* DiligentNativeResourceOwner::ResolveTextureSrv(
    Gfx::TextureHandle handle) const noexcept
{
    const auto* slot = m_Impl->Find(m_Impl->textures, handle);
    return slot ? slot->payload.srv.RawPtr() : nullptr;
}

Diligent::ISampler* DiligentNativeResourceOwner::ResolveSampler(
    Gfx::SamplerHandle handle) const noexcept
{
    const auto* slot = m_Impl->Find(m_Impl->samplers, handle);
    return slot ? slot->payload.sampler.RawPtr() : nullptr;
}

Diligent::IShader* DiligentNativeResourceOwner::ResolveShader(
    Gfx::ShaderHandle handle) const noexcept
{
    const auto* slot = m_Impl->Find(m_Impl->shaders, handle);
    return slot ? slot->payload.shader.RawPtr() : nullptr;
}

Diligent::IPipelineState* DiligentNativeResourceOwner::ResolvePipeline(
    Gfx::PipelineHandle handle) const noexcept
{
    const auto* slot = m_Impl->Find(m_Impl->pipelines, handle);
    return slot ? slot->payload.pipeline.RawPtr() : nullptr;
}

Diligent::IBuffer* DiligentNativeResourceOwner::ResolveBuffer(
    DiligentNativeBufferToken token) const noexcept
{
    if (token.kind != DiligentNativeResourceKind::Buffer)
    {
        return nullptr;
    }
    const auto* slot = m_Impl->FindAny(m_Impl->buffers, token);
    return slot ? slot->payload.buffer.RawPtr() : nullptr;
}

Diligent::ITexture* DiligentNativeResourceOwner::ResolveTexture(
    DiligentNativeTextureToken token) const noexcept
{
    return m_Impl->TextureFor(token).texture.RawPtr();
}

Diligent::ITextureView* DiligentNativeResourceOwner::ResolveTextureSrv(
    DiligentNativeTextureToken token) const noexcept
{
    return m_Impl->TextureFor(token).srv.RawPtr();
}

Diligent::ITextureView* DiligentNativeResourceOwner::ResolveTextureTarget(
    DiligentNativeTextureToken token, std::uint32_t mip, std::uint32_t layer) const noexcept
{
    return m_Impl->TextureFor(token).TargetView(mip, layer);
}

Diligent::ITextureView* DiligentNativeResourceOwner::ResolveTextureStorageView(
    DiligentNativeTextureToken token, std::uint32_t mip) const noexcept
{
    return m_Impl->TextureFor(token).StorageView(mip);
}

Diligent::ISampler* DiligentNativeResourceOwner::ResolveSampler(
    DiligentNativeSamplerToken token) const noexcept
{
    if (token.kind != DiligentNativeResourceKind::Sampler)
    {
        return nullptr;
    }
    const auto* slot = m_Impl->FindAny(m_Impl->samplers, token);
    return slot ? slot->payload.sampler.RawPtr() : nullptr;
}

Diligent::IShader* DiligentNativeResourceOwner::ResolveShader(
    DiligentNativeShaderToken token) const noexcept
{
    if (token.kind != DiligentNativeResourceKind::Shader)
    {
        return nullptr;
    }
    const auto* slot = m_Impl->FindAny(m_Impl->shaders, token);
    return slot ? slot->payload.shader.RawPtr() : nullptr;
}

Diligent::IPipelineState* DiligentNativeResourceOwner::ResolvePipeline(
    DiligentNativePipelineToken token) const noexcept
{
    if (token.kind != DiligentNativeResourceKind::Pipeline)
    {
        return nullptr;
    }
    const auto* slot = m_Impl->FindAny(m_Impl->pipelines, token);
    return slot ? slot->payload.pipeline.RawPtr() : nullptr;
}

} // namespace SagaEngine::Render::Backend
