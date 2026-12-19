// SPDX-License-Identifier: MPL-2.0
/// @file GraphicsCommandList.cpp
/// @brief Recording rules for GraphicsCommandList and the shared submit check.

#include "SagaEngine/Graphics/Commands/GraphicsCommandList.h"

#include "SagaEngine/Graphics/Backend/GraphicsBackend.h"
#include "SagaEngine/Graphics/Bindings/GraphicsBindingTypes.h"

#include <algorithm>
#include <cstdint>
#include <type_traits>
#include <variant>

namespace SagaEngine::Graphics
{

void GraphicsCommandList::Reset() noexcept
{
    m_commands.clear();
    m_passes.clear();
    m_constantBytes.clear();
    m_timingScopeNames.clear();
    m_diagnostics = {};
    m_closed = false;
    m_passOpen = false;
    m_computePassOpen = false;
    m_timingScopeOpen = false;
    m_pipelineSet = false;
    m_indexBufferSet = false;
}

bool GraphicsCommandList::BeginRenderPass(const GraphicsRenderPassDesc& desc)
{
    if (!RequireOpen())
    {
        return false;
    }
    if (m_passOpen || m_computePassOpen)
    {
        return Reject(GraphicsCommandError::RenderPassAlreadyOpen);
    }
    if (desc.colorCount > kMaxColorAttachments)
    {
        return Reject(GraphicsCommandError::InvalidRenderPass);
    }
    for (std::uint32_t i = 0; i < desc.colorCount; ++i)
    {
        const auto& color = desc.colors[i];
        if (!color.target.IsValid() ||
            (IsSwapchainTexture(color.target) &&
             (color.mipLevel != 0u || color.arrayLayer != 0u)))
        {
            return Reject(GraphicsCommandError::InvalidRenderPass);
        }
    }
    if ((desc.colorCount == 0u && !desc.depth.target.IsValid()) ||
        (IsSwapchainTexture(desc.depth.target) && desc.depth.arrayLayer != 0u))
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
    if (!RequireAnyPassOpen())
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
    if (!RequireAnyPassOpen())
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

bool GraphicsCommandList::SetConstants(
    std::uint32_t slot,
    std::span<const std::byte> data)
{
    if (!RequireAnyPassOpen())
    {
        return false;
    }
    // Constants resolve against the bound pipeline's layout, like bindings.
    if (!m_pipelineSet)
    {
        return Reject(GraphicsCommandError::PipelineNotSet);
    }
    // Offsets are 32-bit; a list that large is far past any frame budget.
    if (!IsValidGraphicsInlineConstantSize(data.size()) ||
        m_constantBytes.size() + data.size() > UINT32_MAX)
    {
        return Reject(GraphicsCommandError::InvalidConstants);
    }
    const auto offset = static_cast<std::uint32_t>(m_constantBytes.size());
    m_constantBytes.insert(m_constantBytes.end(), data.begin(), data.end());
    m_commands.emplace_back(SetConstantsCommand{
        slot,
        offset,
        static_cast<std::uint32_t>(data.size())});
    ++m_diagnostics.constantUpdateCount;
    m_diagnostics.constantBytes += data.size();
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

bool GraphicsCommandList::BeginTimingScope(std::string_view name)
{
    if (!RequireOpen())
    {
        return false;
    }
    if (m_passOpen || m_computePassOpen)
    {
        return Reject(GraphicsCommandError::TimingScopeInRenderPass);
    }
    if (m_timingScopeOpen)
    {
        return Reject(GraphicsCommandError::TimingScopeAlreadyOpen);
    }
    if (name.empty())
    {
        return Reject(GraphicsCommandError::InvalidTimingScope);
    }
    const auto nameIndex = static_cast<std::uint32_t>(m_timingScopeNames.size());
    m_timingScopeNames.emplace_back(name);
    m_commands.emplace_back(BeginTimingScopeCommand{nameIndex});
    m_timingScopeOpen = true;
    ++m_diagnostics.timingScopeCount;
    return true;
}

bool GraphicsCommandList::EndTimingScope()
{
    if (!RequireOpen())
    {
        return false;
    }
    if (m_passOpen || m_computePassOpen)
    {
        return Reject(GraphicsCommandError::TimingScopeInRenderPass);
    }
    if (!m_timingScopeOpen)
    {
        return Reject(GraphicsCommandError::TimingScopeNotOpen);
    }
    m_timingScopeOpen = false;
    // A scope with nothing in it has nothing to time, so it leaves no trace.
    if (!m_commands.empty() && std::holds_alternative<BeginTimingScopeCommand>(m_commands.back()))
    {
        m_commands.pop_back();
        m_timingScopeNames.pop_back();
        --m_diagnostics.timingScopeCount;
        return true;
    }
    m_commands.emplace_back(EndTimingScopeCommand{});
    return true;
}

bool GraphicsCommandList::GenerateMips(TextureHandle texture)
{
    if (!RequireOpen())
    {
        return false;
    }
    if (m_passOpen || m_computePassOpen)
    {
        return Reject(GraphicsCommandError::MipGenerationInRenderPass);
    }
    if (!texture.IsValid() || IsSwapchainTexture(texture))
    {
        return Reject(GraphicsCommandError::InvalidHandle);
    }
    m_commands.emplace_back(GenerateMipsCommand{texture});
    return true;
}

bool GraphicsCommandList::BeginComputePass()
{
    if (!RequireOpen())
    {
        return false;
    }
    if (m_passOpen || m_computePassOpen)
    {
        return Reject(GraphicsCommandError::RenderPassAlreadyOpen);
    }
    m_commands.emplace_back(BeginComputePassCommand{});
    m_computePassOpen = true;
    m_pipelineSet = false;
    ++m_diagnostics.computePassCount;
    return true;
}

bool GraphicsCommandList::EndComputePass()
{
    if (!RequireOpen())
    {
        return false;
    }
    if (!m_computePassOpen)
    {
        return Reject(GraphicsCommandError::ComputePassNotOpen);
    }
    m_commands.emplace_back(EndComputePassCommand{});
    m_computePassOpen = false;
    m_pipelineSet = false;
    return true;
}

bool GraphicsCommandList::Dispatch(std::uint32_t groupCountX,
                                   std::uint32_t groupCountY,
                                   std::uint32_t groupCountZ)
{
    if (!RequireOpen())
    {
        return false;
    }
    if (!m_computePassOpen)
    {
        return Reject(GraphicsCommandError::ComputePassNotOpen);
    }
    if (!m_pipelineSet)
    {
        return Reject(GraphicsCommandError::PipelineNotSet);
    }
    if (groupCountX == 0u || groupCountY == 0u || groupCountZ == 0u)
    {
        return Reject(GraphicsCommandError::EmptyDispatch);
    }
    m_commands.emplace_back(DispatchCommand{groupCountX, groupCountY, groupCountZ});
    ++m_diagnostics.dispatchCount;
    return true;
}

bool GraphicsCommandList::Close()
{
    if (!RequireOpen())
    {
        return false;
    }
    if (m_passOpen || m_computePassOpen)
    {
        return Reject(GraphicsCommandError::RenderPassStillOpen);
    }
    if (m_timingScopeOpen)
    {
        return Reject(GraphicsCommandError::TimingScopeStillOpen);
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

bool GraphicsCommandList::IsComputePassOpen() const noexcept
{
    return m_computePassOpen;
}

bool GraphicsCommandList::IsTimingScopeOpen() const noexcept
{
    return m_timingScopeOpen;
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

std::string_view GraphicsCommandList::TimingScopeName(
    const BeginTimingScopeCommand& command) const noexcept
{
    if (command.nameIndex >= m_timingScopeNames.size())
    {
        return {};
    }
    return m_timingScopeNames[command.nameIndex];
}

std::span<const std::byte> GraphicsCommandList::ConstantBytes(
    const SetConstantsCommand& command) const noexcept
{
    if (command.byteOffset > m_constantBytes.size() ||
        command.byteSize > m_constantBytes.size() - command.byteOffset)
    {
        return {};
    }
    return std::span<const std::byte>(m_constantBytes)
        .subspan(command.byteOffset, command.byteSize);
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
    if (m_computePassOpen)
    {
        return Reject(GraphicsCommandError::ComputePassOpen);
    }
    return m_passOpen ? true
                      : Reject(GraphicsCommandError::RenderPassNotOpen);
}

bool GraphicsCommandList::RequireAnyPassOpen() noexcept
{
    if (!RequireOpen())
    {
        return false;
    }
    return m_passOpen || m_computePassOpen
               ? true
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

[[nodiscard]] bool HasSubresource(
    const IGraphicsBackend& backend,
    const GraphicsColorAttachment& color)
{
    const auto query =
        backend.QueryResource(GraphicsResourceKind::Texture, color.target);
    return color.mipLevel < query.textureMipLevels &&
           color.arrayLayer < query.textureArrayLayers;
}

[[nodiscard]] GraphicsSubmitFailure CheckMipGeneration(
    const IGraphicsBackend& backend,
    TextureHandle texture)
{
    const auto query = backend.QueryResource(GraphicsResourceKind::Texture, texture);
    if (!query.valid || !query.live)
    {
        return GraphicsSubmitFailure::UnknownResource;
    }
    const bool filled = HasFlag(query.textureUsage, TextureUsageFlags::RenderTarget) &&
                        HasFlag(query.textureUsage, TextureUsageFlags::Sampled);
    return filled && query.textureMipLevels > 1u
               ? GraphicsSubmitFailure::None
               : GraphicsSubmitFailure::CannotGenerateMips;
}

/// Follows which inline constants are set and which the bound binding set's
/// layout declares, so each draw can be checked against its layout.
class InlineConstantTracker
{
public:
    void ResetPass() noexcept
    {
        m_set.clear();
        m_declared.clear();
    }

    /// A new binding set keeps the values of the slots its layout declares
    /// with the same size, and drops the rest.
    void BindLayout(const GraphicsBindingLayoutQueryResult& layout)
    {
        m_declared.clear();
        for (const auto& slot : layout.canonicalLayout.slots)
        {
            if (slot.type == GraphicsBindingType::InlineConstants)
            {
                m_declared.push_back({slot.slot, slot.constantBytes});
            }
        }
        std::erase_if(m_set, [this](const SlotBytes& entry) {
            return std::none_of(m_declared.begin(), m_declared.end(), [&](const SlotBytes& declared) {
                return declared.slot == entry.slot && declared.bytes == entry.bytes;
            });
        });
    }

    [[nodiscard]] GraphicsSubmitFailure Set(const SetConstantsCommand& command)
    {
        m_frameBytes += AlignUp(command.byteSize);
        if (m_frameBytes > kMaxGraphicsFrameConstantBytes)
        {
            return GraphicsSubmitFailure::ConstantUploadOverflow;
        }
        for (auto& entry : m_set)
        {
            if (entry.slot == command.slot)
            {
                entry.bytes = command.byteSize;
                return GraphicsSubmitFailure::None;
            }
        }
        m_set.push_back({command.slot, command.byteSize});
        return GraphicsSubmitFailure::None;
    }

    /// True when every declared slot is set with its declared size and
    /// nothing else is set.
    [[nodiscard]] bool MatchesLayout() const noexcept
    {
        if (m_set.size() != m_declared.size())
        {
            return false;
        }
        for (const auto& declared : m_declared)
        {
            bool found = false;
            for (const auto& entry : m_set)
            {
                found = found || (entry.slot == declared.slot &&
                                  entry.bytes == declared.bytes);
            }
            if (!found)
            {
                return false;
            }
        }
        return true;
    }

private:
    struct SlotBytes
    {
        std::uint32_t slot = 0;
        std::uint32_t bytes = 0;
    };

    [[nodiscard]] static std::uint64_t AlignUp(std::uint64_t value) noexcept
    {
        constexpr auto alignment = kGraphicsConstantUploadAlignment;
        return (value + alignment - 1u) / alignment * alignment;
    }

    std::vector<SlotBytes> m_set;
    std::vector<SlotBytes> m_declared;
    std::uint64_t m_frameBytes = 0;
};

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
            const auto& color = pass.colors[i];
            if (!IsLiveTarget(backend, color.target))
            {
                return GraphicsSubmitFailure::UnknownResource;
            }
            if (!IsSwapchainTexture(color.target) &&
                !HasSubresource(backend, color))
            {
                return GraphicsSubmitFailure::InvalidRenderTarget;
            }
        }
        if (pass.depth.target.IsValid() &&
            !IsLiveTarget(backend, pass.depth.target))
        {
            return GraphicsSubmitFailure::UnknownResource;
        }
        if (pass.depth.target.IsValid() && !IsSwapchainTexture(pass.depth.target) &&
            pass.depth.arrayLayer >=
                backend.QueryResource(GraphicsResourceKind::Texture, pass.depth.target)
                    .textureArrayLayers)
        {
            return GraphicsSubmitFailure::InvalidRenderTarget;
        }
    }

    InlineConstantTracker constants;
    bool inComputePass = false;
    for (const auto& command : commands.Commands())
    {
        bool live = true;
        auto failure = GraphicsSubmitFailure::None;
        std::visit(
            [&](const auto& cmd)
            {
                using T = std::decay_t<decltype(cmd)>;
                if constexpr (
                    std::is_same_v<T, BeginRenderPassCommand> ||
                    std::is_same_v<T, EndRenderPassCommand> ||
                    std::is_same_v<T, BeginComputePassCommand> ||
                    std::is_same_v<T, EndComputePassCommand>)
                {
                    constants.ResetPass();
                    inComputePass = std::is_same_v<T, BeginComputePassCommand>;
                }
                else if constexpr (std::is_same_v<T, SetPipelineCommand>)
                {
                    const auto query =
                        backend.QueryResource(GraphicsResourceKind::Pipeline, cmd.pipeline);
                    live = query.valid && query.live;
                    if (live && query.computePipeline != inComputePass)
                    {
                        failure = GraphicsSubmitFailure::PipelineKindMismatch;
                    }
                }
                else if constexpr (std::is_same_v<T, SetBindingSetCommand>)
                {
                    const auto query = backend.QueryBindingSet(cmd.bindingSet);
                    live = query.valid && query.live;
                    if (live)
                    {
                        constants.BindLayout(
                            backend.QueryBindingLayout(query.layout));
                    }
                }
                else if constexpr (std::is_same_v<T, SetConstantsCommand>)
                {
                    failure = constants.Set(cmd);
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
                else if constexpr (
                    std::is_same_v<T, DrawCommand> ||
                    std::is_same_v<T, DrawIndexedCommand> ||
                    std::is_same_v<T, DispatchCommand>)
                {
                    if (!constants.MatchesLayout())
                    {
                        failure = GraphicsSubmitFailure::ConstantsMismatch;
                    }
                }
                else if constexpr (std::is_same_v<T, GenerateMipsCommand>)
                {
                    failure = CheckMipGeneration(backend, cmd.texture);
                }
            },
            command);
        if (!live)
        {
            return GraphicsSubmitFailure::UnknownResource;
        }
        if (failure != GraphicsSubmitFailure::None)
        {
            return failure;
        }
    }

    return GraphicsSubmitFailure::None;
}

} // namespace SagaEngine::Graphics
