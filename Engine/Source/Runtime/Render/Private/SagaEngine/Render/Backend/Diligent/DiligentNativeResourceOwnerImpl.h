// SPDX-License-Identifier: MPL-2.0
/// @file DiligentNativeResourceOwnerImpl.h
/// @brief The native resource owner's state, and the handle and diagnostic
///        helpers the DiligentNativeResource*.cpp files share. Private to them.

#pragma once

#include "SagaEngine/Render/Backend/Diligent/DiligentNativeResourceOwner.h"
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

namespace Gfx = ::SagaEngine::Graphics;

} // namespace SagaEngine::Render::Backend

namespace SagaEngine::Render::Backend::DiligentNativeResourceDetail
{

template <typename HandleT>
[[nodiscard]] inline bool SameHandle(HandleT lhs, HandleT rhs) noexcept
{
    return lhs.index == rhs.index && lhs.generation == rhs.generation;
}

[[nodiscard]] inline Diligent::BIND_FLAGS ToBindFlags(Gfx::BufferUsage usage) noexcept
{
    using namespace Diligent;
    switch (usage)
    {
    case Gfx::BufferUsage::Vertex:
        return BIND_VERTEX_BUFFER;
    case Gfx::BufferUsage::Index:
        return BIND_INDEX_BUFFER;
    case Gfx::BufferUsage::Uniform:
        return BIND_UNIFORM_BUFFER;
    case Gfx::BufferUsage::Storage:
    default:
        return BIND_NONE;
    }
}

} // namespace SagaEngine::Render::Backend::DiligentNativeResourceDetail

namespace SagaEngine::Render::Backend
{
using namespace DiligentNativeResourceDetail;

struct DiligentNativeResourceOwner::Impl
{
    template <typename HandleT, typename PayloadT>
    struct Slot
    {
        DiligentNativeResourceToken token{};
        HandleT handle{};
        std::uint64_t serial = 0;
        std::uint64_t creationSerial = 0;
        std::uint64_t lastUseSerial = 0;
        std::uint64_t retireSerial = 0;
        std::uint64_t logicalBytes = 0;
        std::string debugName;
        bool live = false;
        bool pendingDestroy = false;
        PayloadT payload{};
    };

    struct BufferPayload
    {
        Diligent::RefCntAutoPtr<Diligent::IBuffer> buffer;
    };

    using TexturePayload = DiligentNativeTexture;

    struct SamplerPayload
    {
        Diligent::RefCntAutoPtr<Diligent::ISampler> sampler;
        Gfx::SamplerDesc desc{};
    };

    struct ShaderPayload
    {
        Diligent::RefCntAutoPtr<Diligent::IShader> shader;
        Gfx::ShaderDesc desc{};
    };

    struct PipelinePayload
    {
        Diligent::RefCntAutoPtr<Diligent::IPipelineState> pipeline;
        Gfx::PipelineDesc desc{};
    };

    DiligentDeviceServices services{};
    std::uint64_t nextSerial = 1;
    std::uint32_t nextNativeIndex = 1;
    std::uint32_t nextBufferIndex = 1;
    std::uint32_t nextTextureIndex = 1;

    std::vector<Slot<Gfx::BufferHandle, BufferPayload>> buffers;
    std::vector<Slot<Gfx::TextureHandle, TexturePayload>> textures;
    std::vector<Slot<Gfx::SamplerHandle, SamplerPayload>> samplers;
    std::vector<Slot<Gfx::ShaderHandle, ShaderPayload>> shaders;
    std::vector<Slot<Gfx::PipelineHandle, PipelinePayload>> pipelines;

    template <typename SlotT, typename HandleT>
    [[nodiscard]] SlotT* Find(
        std::vector<SlotT>& slots,
        HandleT handle) noexcept
    {
        for (auto& slot : slots)
        {
            if (slot.live && SameHandle(slot.handle, handle))
            {
                return &slot;
            }
        }
        return nullptr;
    }

    template <typename SlotT>
    [[nodiscard]] SlotT* Find(
        std::vector<SlotT>& slots,
        DiligentNativeResourceToken token) noexcept
    {
        if (!token.IsValid())
        {
            return nullptr;
        }
        for (auto& slot : slots)
        {
            if (slot.live && slot.token == token)
            {
                return &slot;
            }
        }
        return nullptr;
    }

    template <typename SlotT, typename HandleT>
    [[nodiscard]] SlotT* FindAny(
        std::vector<SlotT>& slots,
        HandleT handle) noexcept
    {
        for (auto& slot : slots)
        {
            if ((slot.live || slot.pendingDestroy) &&
                SameHandle(slot.handle, handle))
            {
                return &slot;
            }
        }
        return nullptr;
    }

    template <typename SlotT>
    [[nodiscard]] SlotT* FindAny(
        std::vector<SlotT>& slots,
        DiligentNativeResourceToken token) noexcept
    {
        if (!token.IsValid())
        {
            return nullptr;
        }
        for (auto& slot : slots)
        {
            if ((slot.live || slot.pendingDestroy) && slot.token == token)
            {
                return &slot;
            }
        }
        return nullptr;
    }

    template <typename SlotT, typename HandleT>
    [[nodiscard]] const SlotT* Find(
        const std::vector<SlotT>& slots,
        HandleT handle) const noexcept
    {
        for (const auto& slot : slots)
        {
            if (slot.live && SameHandle(slot.handle, handle))
            {
                return &slot;
            }
        }
        return nullptr;
    }

    template <typename SlotT>
    [[nodiscard]] const SlotT* Find(
        const std::vector<SlotT>& slots,
        DiligentNativeResourceToken token) const noexcept
    {
        if (!token.IsValid())
        {
            return nullptr;
        }
        for (const auto& slot : slots)
        {
            if (slot.live && slot.token == token)
            {
                return &slot;
            }
        }
        return nullptr;
    }

    template <typename SlotT>
    [[nodiscard]] const SlotT* FindAny(
        const std::vector<SlotT>& slots,
        DiligentNativeResourceToken token) const noexcept
    {
        if (!token.IsValid())
        {
            return nullptr;
        }
        for (const auto& slot : slots)
        {
            if ((slot.live || slot.pendingDestroy) && slot.token == token)
            {
                return &slot;
            }
        }
        return nullptr;
    }

    [[nodiscard]] const TexturePayload& TextureFor(DiligentNativeTextureToken token) const noexcept
    {
        static const TexturePayload kNone{};
        const auto* slot = FindAny(textures, token);
        return slot && token.kind == DiligentNativeResourceKind::Texture ? slot->payload : kNone;
    }

    template <typename SlotT, typename HandleT>
    void MarkUsed(
        std::vector<SlotT>& slots,
        HandleT handle,
        std::uint64_t serial) noexcept
    {
        if (serial == 0u)
        {
            return;
        }

        if (auto* slot = FindAny(slots, handle))
        {
            slot->lastUseSerial = std::max(slot->lastUseSerial, serial);
            if (slot->pendingDestroy)
            {
                slot->retireSerial = slot->lastUseSerial;
            }
        }
    }

    [[nodiscard]] DiligentNativeResourceToken AllocateToken(
        DiligentNativeResourceKind kind) noexcept
    {
        if (kind == DiligentNativeResourceKind::Invalid)
        {
            return {};
        }
        return {kind, nextNativeIndex++, 1u};
    }

    template <typename SlotT>
    [[nodiscard]] bool ContainsToken(
        const std::vector<SlotT>& slots,
        DiligentNativeResourceToken token) const noexcept
    {
        if (!token.IsValid())
        {
            return false;
        }
        for (const auto& slot : slots)
        {
            if ((slot.live || slot.pendingDestroy) && slot.token == token)
            {
                return true;
            }
        }
        return false;
    }

    template <typename SlotT>
    static void RetireSlots(
        std::vector<SlotT>& slots,
        std::uint64_t completedSerial) noexcept
    {
        slots.erase(
            std::remove_if(
                slots.begin(),
                slots.end(),
                [completedSerial](const SlotT& slot)
                {
                    return slot.pendingDestroy &&
                           slot.retireSerial <= completedSerial;
                }),
            slots.end());
    }
};

} // namespace SagaEngine::Render::Backend
