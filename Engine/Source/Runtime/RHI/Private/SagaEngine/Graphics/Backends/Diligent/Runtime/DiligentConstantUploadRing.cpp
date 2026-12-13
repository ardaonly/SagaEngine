// SPDX-License-Identifier: MPL-2.0
/// @file DiligentConstantUploadRing.cpp
/// @brief GPU memory for the inline constants of each frame.

#include "SagaEngine/Graphics/Backends/Diligent/Runtime/DiligentConstantUploadRing.h"

#include "DeviceContext.h"
#include "RenderDevice.h"

#include <algorithm>
#include <cstring>

namespace SagaEngine::Graphics::Backends::Diligent::Runtime
{

DiligentConstantUploadRing::~DiligentConstantUploadRing()
{
    Release();
}

void DiligentConstantUploadRing::Configure(
    std::uint32_t frameSlotCount,
    std::uint64_t alignment)
{
    m_slots.clear();
    m_slots.resize(std::max(frameSlotCount, 1u));
    m_activeSlot = 0;
    m_activeChunk = 0;
    m_alignment = std::max<std::uint64_t>(alignment, 16u);
}

void DiligentConstantUploadRing::Release() noexcept
{
    m_slots.clear();
    m_activeSlot = 0;
    m_activeChunk = 0;
}

void DiligentConstantUploadRing::BeginFrame(std::uint32_t frameSlot)
{
    if (m_slots.empty())
    {
        Configure(1u, m_alignment);
    }
    m_activeSlot = frameSlot % static_cast<std::uint32_t>(m_slots.size());
    m_activeChunk = 0;
    for (auto& chunk : m_slots[m_activeSlot])
    {
        chunk.cursor = 0;
        chunk.uploaded = 0;
    }
    m_diagnostics.frameBytes = 0;
}

ConstantSlice DiligentConstantUploadRing::Allocate(
    std::span<const std::byte> bytes)
{
    if (bytes.empty() || bytes.size() > kChunkBytes)
    {
        return {};
    }
    auto& chunks = ActiveChunks();
    for (;;)
    {
        if (m_activeChunk == chunks.size())
        {
            chunks.emplace_back();
        }
        auto& chunk = chunks[m_activeChunk];
        if (chunk.staging.empty())
        {
            chunk.staging.resize(static_cast<std::size_t>(kChunkBytes));
        }
        const auto offset =
            (chunk.cursor + m_alignment - 1u) / m_alignment * m_alignment;
        if (offset + bytes.size() > kChunkBytes)
        {
            if (m_activeChunk + 1u == kMaxChunks)
            {
                ++m_diagnostics.overflowCount;
                return {};
            }
            ++m_activeChunk;
            ++m_diagnostics.secondaryChunkCount;
            continue;
        }
        std::memcpy(chunk.staging.data() + offset, bytes.data(), bytes.size());
        chunk.cursor = offset + bytes.size();
        m_diagnostics.frameBytes += bytes.size();
        m_diagnostics.peakFrameBytes =
            std::max(m_diagnostics.peakFrameBytes, m_diagnostics.frameBytes);
        return {
            m_activeChunk,
            static_cast<std::uint32_t>(offset),
            static_cast<std::uint32_t>(bytes.size())};
    }
}

DiligentConstantUploadRing::Mark DiligentConstantUploadRing::Position()
    const noexcept
{
    const auto* chunks = ActiveChunksIfAny();
    const bool hasChunk = chunks && m_activeChunk < chunks->size();
    return {
        m_activeChunk,
        hasChunk ? (*chunks)[m_activeChunk].cursor : 0u,
        m_diagnostics.frameBytes};
}

void DiligentConstantUploadRing::Rewind(Mark mark) noexcept
{
    if (m_slots.empty())
    {
        return;
    }
    auto& chunks = m_slots[m_activeSlot];
    for (std::uint32_t i = mark.chunk; i < chunks.size(); ++i)
    {
        auto& chunk = chunks[i];
        const auto keep = i == mark.chunk ? mark.cursor : 0u;
        chunk.cursor = std::max(std::min(chunk.cursor, keep), chunk.uploaded);
    }
    m_activeChunk = mark.chunk;
    m_diagnostics.frameBytes =
        std::min(m_diagnostics.frameBytes, mark.frameBytes);
}

bool DiligentConstantUploadRing::Upload(
    ::Diligent::IRenderDevice& device,
    ::Diligent::IDeviceContext& context)
{
    if (m_slots.empty())
    {
        return true;
    }
    for (auto& chunk : ActiveChunks())
    {
        if (chunk.cursor <= chunk.uploaded)
        {
            continue;
        }
        if (!chunk.buffer)
        {
            ::Diligent::BufferDesc desc;
            desc.Name = "Saga inline constants";
            desc.Size = kChunkBytes;
            desc.Usage = ::Diligent::USAGE_DEFAULT;
            desc.BindFlags = ::Diligent::BIND_UNIFORM_BUFFER;
            device.CreateBuffer(desc, nullptr, &chunk.buffer);
            if (!chunk.buffer)
            {
                ++m_diagnostics.bufferCreateFailures;
                return false;
            }
        }
        context.UpdateBuffer(
            chunk.buffer,
            chunk.uploaded,
            chunk.cursor - chunk.uploaded,
            chunk.staging.data() + chunk.uploaded,
            ::Diligent::RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
        m_diagnostics.uploadedBytes += chunk.cursor - chunk.uploaded;
        chunk.uploaded = chunk.cursor;
    }
    return true;
}

::Diligent::IBuffer* DiligentConstantUploadRing::Buffer(
    std::uint32_t chunk) const noexcept
{
    const auto* chunks = ActiveChunksIfAny();
    return chunks && chunk < chunks->size() ? (*chunks)[chunk].buffer.RawPtr()
                                            : nullptr;
}

std::uint64_t DiligentConstantUploadRing::Alignment() const noexcept
{
    return m_alignment;
}

ConstantUploadDiagnostics DiligentConstantUploadRing::Diagnostics()
    const noexcept
{
    return m_diagnostics;
}

std::vector<DiligentConstantUploadRing::Chunk>&
DiligentConstantUploadRing::ActiveChunks()
{
    if (m_slots.empty())
    {
        Configure(1u, m_alignment);
    }
    return m_slots[m_activeSlot];
}

const std::vector<DiligentConstantUploadRing::Chunk>*
DiligentConstantUploadRing::ActiveChunksIfAny() const noexcept
{
    return m_slots.empty() ? nullptr : &m_slots[m_activeSlot];
}

} // namespace SagaEngine::Graphics::Backends::Diligent::Runtime
