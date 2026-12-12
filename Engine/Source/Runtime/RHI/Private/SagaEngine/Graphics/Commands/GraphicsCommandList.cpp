// SPDX-License-Identifier: MPL-2.0
/// @file GraphicsCommandList.cpp
/// @brief Recording rules for GraphicsCommandList and the shared submit check.

#include "SagaEngine/Graphics/Commands/GraphicsCommandList.h"

#include "SagaEngine/Graphics/Backend/GraphicsBackend.h"

#include <type_traits>

namespace SagaEngine::Graphics
{

void GraphicsCommandList::Reset() noexcept
{
    m_commands.clear();
    m_passes.clear();
    m_diagnostics = {};
    m_closed = false;
    m_passOpen = false;
    m_pipelineSet = false;
    m_indexBufferSet = false;
}

bool GraphicsCommandList::BeginRenderPass(const GraphicsRenderPassDesc& desc)
{
    if (!RequireOpen())
    {
        return false;
    }
    if (m_passOpen)
    {
        return Reject(GraphicsCommandError::RenderPassAlreadyOpen);
    }
    if (desc.colorCount > kMaxColorAttachments)
    {
        return Reject(GraphicsCommandError::InvalidRenderPass);
    }
    for (std::uint32_t i = 0; i < desc.colorCount; ++i)
    {
        if (!desc.colors[i].target.IsValid())
        {
            return Reject(GraphicsCommandError::InvalidRenderPass);
        }
    }
    if (desc.colorCount == 0u && !desc.depth.target.IsValid())
    {
        return Reject(GraphicsCommandError::InvalidRenderPass);
    }

    const auto passIndex = static_cast<std::uint32_t>(m_passes.size());
    m_passes.push_back(desc);
    m_commands.emplace_back(BeginRenderPassCommand{passIndex});
    m_passOpen = true;
    m_pipelineSet = false;
    m_indexBufferSet = false;
    ++m_diagnostics.passCount;
    return true;
}

bool GraphicsCommandList::EndRenderPass()
{
    if (!RequirePassOpen())
    {
        return false;
    }
    m_commands.emplace_back(EndRenderPassCommand{});
    m_passOpen = false;
    m_pipelineSet = false;
    m_indexBufferSet = false;
    return true;
}

bool GraphicsCommandList::SetPipeline(PipelineHandle pipeline)
{
    if (!RequirePassOpen())
    {
        return false;
    }
    if (!pipeline.IsValid())
    {
        return Reject(GraphicsCommandError::InvalidHandle);
    }
    m_commands.emplace_back(SetPipelineCommand{pipeline});
    m_pipelineSet = true;
    return true;
}

bool GraphicsCommandList::SetBindingSet(BindingSetHandle bindingSet)
{
    if (!RequirePassOpen())
    {
        return false;
    }
    if (!bindingSet.IsValid())
    {
        return Reject(GraphicsCommandError::InvalidHandle);
    }
    // Binding sets resolve against the bound pipeline's layout.
    if (!m_pipelineSet)
    {
        return Reject(GraphicsCommandError::PipelineNotSet);
    }
    m_commands.emplace_back(SetBindingSetCommand{bindingSet});
    return true;
}

bool GraphicsCommandList::SetVertexBuffer(
    BufferHandle buffer,
    std::uint32_t slot,
    std::uint64_t offsetBytes)
{
    if (!RequirePassOpen())
    {
        return false;
    }
    if (!buffer.IsValid())
    {
        return Reject(GraphicsCommandError::InvalidHandle);
    }
    if (slot >= kMaxVertexBufferSlots)
    {
        return Reject(GraphicsCommandError::VertexSlotOutOfRange);
    }
    m_commands.emplace_back(SetVertexBufferCommand{slot, buffer, offsetBytes});
    return true;
}

bool GraphicsCommandList::SetIndexBuffer(
    BufferHandle buffer,
    GraphicsIndexFormat format,
    std::uint64_t offsetBytes)
{
    if (!RequirePassOpen())
    {
        return false;
    }
    if (!buffer.IsValid())
    {
        return Reject(GraphicsCommandError::InvalidHandle);
    }
    m_commands.emplace_back(SetIndexBufferCommand{buffer, offsetBytes, format});
    m_indexBufferSet = true;
    return true;
}

bool GraphicsCommandList::SetViewport(const GraphicsViewport& viewport)
{
    if (!RequirePassOpen())
    {
        return false;
    }
    m_commands.emplace_back(SetViewportCommand{viewport});
    return true;
}

bool GraphicsCommandList::SetScissor(const GraphicsScissor& scissor)
{
    if (!RequirePassOpen())
    {
        return false;
    }
    m_commands.emplace_back(SetScissorCommand{scissor});
    return true;
}

bool GraphicsCommandList::Draw(const GraphicsDrawArgs& args)
{
    if (!RequirePassOpen())
    {
        return false;
    }
    if (!m_pipelineSet)
    {
        return Reject(GraphicsCommandError::PipelineNotSet);
    }
    if (args.vertexCount == 0u || args.instanceCount == 0u)
    {
        return Reject(GraphicsCommandError::EmptyDraw);
    }
    m_commands.emplace_back(DrawCommand{args});
    ++m_diagnostics.drawCount;
    return true;
}

bool GraphicsCommandList::DrawIndexed(const GraphicsDrawIndexedArgs& args)
{
    if (!RequirePassOpen())
    {
        return false;
    }
    if (!m_pipelineSet)
    {
        return Reject(GraphicsCommandError::PipelineNotSet);
    }
    if (!m_indexBufferSet)
    {
        return Reject(GraphicsCommandError::IndexBufferNotSet);
    }
    if (args.indexCount == 0u || args.instanceCount == 0u)
    {
        return Reject(GraphicsCommandError::EmptyDraw);
    }
    m_commands.emplace_back(DrawIndexedCommand{args});
    ++m_diagnostics.drawCount;
    ++m_diagnostics.indexedDrawCount;
    return true;
}

bool GraphicsCommandList::Close()
{
    if (!RequireOpen())
    {
        return false;
    }
    if (m_passOpen)
    {
        return Reject(GraphicsCommandError::RenderPassStillOpen);
    }
    m_closed = true;
    return true;
}

bool GraphicsCommandList::IsClosed() const noexcept
{
    return m_closed;
}

bool GraphicsCommandList::IsRenderPassOpen() const noexcept
{
    return m_passOpen;
}

std::span<const GraphicsCommand> GraphicsCommandList::Commands()
    const noexcept
{
    return m_commands;
}

std::span<const GraphicsRenderPassDesc> GraphicsCommandList::RenderPasses()
    const noexcept
{
    return m_passes;
}

GraphicsCommandListDiagnostics GraphicsCommandList::Diagnostics()
    const noexcept
{
    return m_diagnostics;
}

bool GraphicsCommandList::Reject(GraphicsCommandError error) noexcept
{
    m_diagnostics.lastError = error;
    ++m_diagnostics.rejectedCommandCount;
    return false;
}

bool GraphicsCommandList::RequireOpen() noexcept
{
    return m_closed ? Reject(GraphicsCommandError::ListClosed) : true;
}

bool GraphicsCommandList::RequirePassOpen() noexcept
{
    if (!RequireOpen())
    {
        return false;
    }
    return m_passOpen ? true
                      : Reject(GraphicsCommandError::RenderPassNotOpen);
}

namespace
{

[[nodiscard]] bool IsLiveResource(
    const IGraphicsBackend& backend,
    GraphicsResourceKind kind,
    GraphicsHandle handle)
{
    const auto query = backend.QueryResource(kind, handle);
    return query.valid && query.live;
}

[[nodiscard]] bool IsLiveTarget(
    const IGraphicsBackend& backend,
    TextureHandle target)
{
    if (IsSwapchainTexture(target))
    {
        return backend.GetSwapchainTexture().IsValid();
    }
    return IsLiveResource(backend, GraphicsResourceKind::Texture, target);
}

} // namespace

GraphicsSubmitFailure ValidateCommandListResources(
    const GraphicsCommandList& commands,
    const IGraphicsBackend& backend)
{
    if (!commands.IsClosed())
    {
        return GraphicsSubmitFailure::ListNotClosed;
    }

    const auto passes = commands.RenderPasses();
    for (const auto& pass : passes)
    {
        for (std::uint32_t i = 0; i < pass.colorCount; ++i)
        {
            if (!IsLiveTarget(backend, pass.colors[i].target))
            {
                return GraphicsSubmitFailure::UnknownResource;
            }
        }
        if (pass.depth.target.IsValid() &&
            !IsLiveTarget(backend, pass.depth.target))
        {
            return GraphicsSubmitFailure::UnknownResource;
        }
    }

    for (const auto& command : commands.Commands())
    {
        bool live = true;
        std::visit(
            [&](const auto& cmd)
            {
                using T = std::decay_t<decltype(cmd)>;
                if constexpr (std::is_same_v<T, SetPipelineCommand>)
                {
                    live = IsLiveResource(
                        backend,
                        GraphicsResourceKind::Pipeline,
                        cmd.pipeline);
                }
                else if constexpr (std::is_same_v<T, SetBindingSetCommand>)
                {
                    const auto query = backend.QueryBindingSet(cmd.bindingSet);
                    live = query.valid && query.live;
                }
                else if constexpr (
                    std::is_same_v<T, SetVertexBufferCommand> ||
                    std::is_same_v<T, SetIndexBufferCommand>)
                {
                    live = IsLiveResource(
                        backend,
                        GraphicsResourceKind::Buffer,
                        cmd.buffer);
                }
            },
            command);
        if (!live)
        {
            return GraphicsSubmitFailure::UnknownResource;
        }
    }

    return GraphicsSubmitFailure::None;
}

} // namespace SagaEngine::Graphics
