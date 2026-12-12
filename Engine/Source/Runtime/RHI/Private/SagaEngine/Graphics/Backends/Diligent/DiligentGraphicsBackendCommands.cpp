// SPDX-License-Identifier: MPL-2.0
/// @file DiligentGraphicsBackendCommands.cpp
/// @brief Replays a GraphicsCommandList on the Diligent immediate context.

#include "SagaEngine/Graphics/Backends/Diligent/DiligentGraphicsBackend.h"

#include "SagaEngine/Graphics/Backends/Diligent/Runtime/DiligentBindingCache.h"
#include "SagaEngine/Render/Backend/Diligent/DiligentFrameSlotTracker.h"
#include "SagaEngine/Render/Backend/Diligent/DiligentNativeResourceOwner.h"

#include "Buffer.h"
#include "DeviceContext.h"
#include "PipelineState.h"
#include "ShaderResourceBinding.h"
#include "SwapChain.h"
#include "Texture.h"
#include "TextureView.h"

#include <array>
#include <type_traits>
#include <variant>
#include <vector>

namespace SagaEngine::Graphics::Backends::Diligent
{

namespace
{

struct NativeBeginPass
{
    std::array<::Diligent::ITextureView*, kMaxColorAttachments> rtvs{};
    std::array<bool, kMaxColorAttachments> clearColor{};
    std::array<std::array<float, 4>, kMaxColorAttachments> clearValues{};
    std::uint32_t rtvCount = 0;
    ::Diligent::ITextureView* dsv = nullptr;
    bool clearDepth = false;
    float depthValue = 1.0f;
    std::uint8_t stencilValue = 0;
};

struct NativeSetPipeline
{
    ::Diligent::IPipelineState* pipeline = nullptr;
};

struct NativeCommitBindings
{
    ::Diligent::IShaderResourceBinding* srb = nullptr;
};

struct NativeSetVertexBuffer
{
    std::uint32_t slot = 0;
    ::Diligent::IBuffer* buffer = nullptr;
    std::uint64_t offset = 0;
};

struct NativeSetIndexBuffer
{
    ::Diligent::IBuffer* buffer = nullptr;
    std::uint64_t offset = 0;
};

struct NativeDrawIndexed
{
    GraphicsDrawIndexedArgs args{};
    ::Diligent::VALUE_TYPE indexType = ::Diligent::VT_UINT32;
};

using NativeOp = std::variant<
    NativeBeginPass,
    NativeSetPipeline,
    NativeCommitBindings,
    NativeSetVertexBuffer,
    NativeSetIndexBuffer,
    SetViewportCommand,
    SetScissorCommand,
    DrawCommand,
    NativeDrawIndexed>;

[[nodiscard]] ::Diligent::VALUE_TYPE ToNativeIndexType(
    GraphicsIndexFormat format) noexcept
{
    return format == GraphicsIndexFormat::Uint16 ? ::Diligent::VT_UINT16
                                                 : ::Diligent::VT_UINT32;
}

} // namespace

TextureHandle DiligentGraphicsBackend::GetSwapchainTexture() const noexcept
{
    if (m_Headless || !m_Runtime || !m_LastStatus.initialized ||
        !m_Runtime->SwapChain())
    {
        return {};
    }
    return SwapchainTextureHandle();
}

GraphicsExtent DiligentGraphicsBackend::GetSwapchainExtent() const noexcept
{
    if (!GetSwapchainTexture().IsValid())
    {
        return {};
    }
    const auto& desc = m_Runtime->SwapChain()->GetDesc();
    return {desc.Width, desc.Height};
}

GraphicsSubmitFailure DiligentGraphicsBackend::GetLastSubmitFailure()
    const noexcept
{
    return m_LastSubmitFailure;
}

bool DiligentGraphicsBackend::Submit(const GraphicsCommandList& commands)
{
    if (m_Headless)
    {
        m_LastSubmitFailure =
            m_HeadlessStatus.initialized
                ? ValidateCommandListResources(commands, *this)
                : GraphicsSubmitFailure::BackendNotInitialized;
        return m_LastSubmitFailure == GraphicsSubmitFailure::None;
    }

    if (!CanRenderFrame() || !m_Runtime->Context() || !m_NativeOwner)
    {
        m_LastSubmitFailure = GraphicsSubmitFailure::BackendNotInitialized;
        return false;
    }
    if (!m_Runtime->FrameSlots().ActiveFrameOpen())
    {
        m_LastSubmitFailure = GraphicsSubmitFailure::FrameNotOpen;
        return false;
    }

    m_LastSubmitFailure = ValidateCommandListResources(commands, *this);
    if (m_LastSubmitFailure != GraphicsSubmitFailure::None)
    {
        return false;
    }
    return SubmitNative(commands);
}

bool DiligentGraphicsBackend::SubmitNative(const GraphicsCommandList& commands)
{
    auto* swapChain = m_Runtime->SwapChain();
    const auto resolveColorTarget =
        [&](TextureHandle target) -> ::Diligent::ITextureView*
    {
        if (IsSwapchainTexture(target))
        {
            return swapChain ? swapChain->GetCurrentBackBufferRTV() : nullptr;
        }
        auto* texture = m_NativeOwner->ResolveTexture(
            m_Textures.NativeToken(target));
        return texture ? texture->GetDefaultView(
                             ::Diligent::TEXTURE_VIEW_RENDER_TARGET)
                       : nullptr;
    };
    const auto resolveDepthTarget =
        [&](TextureHandle target) -> ::Diligent::ITextureView*
    {
        if (IsSwapchainTexture(target))
        {
            return swapChain ? swapChain->GetDepthBufferDSV() : nullptr;
        }
        auto* texture = m_NativeOwner->ResolveTexture(
            m_Textures.NativeToken(target));
        return texture ? texture->GetDefaultView(
                             ::Diligent::TEXTURE_VIEW_DEPTH_STENCIL)
                       : nullptr;
    };

    // Resolve the whole list first so a bad handle stops the submit before
    // any native work is recorded.
    std::vector<NativeOp> ops;
    ops.reserve(commands.Commands().size());
    const auto passes = commands.RenderPasses();
    PipelineHandle currentPipeline{};
    ::Diligent::VALUE_TYPE indexType = ::Diligent::VT_UINT32;
    auto failure = GraphicsSubmitFailure::None;

    for (const auto& command : commands.Commands())
    {
        std::visit(
            [&](const auto& cmd)
            {
                using T = std::decay_t<decltype(cmd)>;
                if constexpr (std::is_same_v<T, BeginRenderPassCommand>)
                {
                    const auto& desc = passes[cmd.passIndex];
                    NativeBeginPass pass{};
                    pass.rtvCount = desc.colorCount;
                    for (std::uint32_t i = 0; i < desc.colorCount; ++i)
                    {
                        const auto& color = desc.colors[i];
                        pass.rtvs[i] = resolveColorTarget(color.target);
                        pass.clearColor[i] =
                            color.load == GraphicsLoadOp::Clear;
                        pass.clearValues[i] = color.clearColor;
                        if (!pass.rtvs[i])
                        {
                            failure = GraphicsSubmitFailure::InvalidRenderTarget;
                        }
                    }
                    if (desc.depth.target.IsValid())
                    {
                        pass.dsv = resolveDepthTarget(desc.depth.target);
                        pass.clearDepth =
                            desc.depth.load == GraphicsLoadOp::Clear;
                        pass.depthValue = desc.depth.clearDepth;
                        pass.stencilValue = desc.depth.clearStencil;
                        if (!pass.dsv)
                        {
                            failure = GraphicsSubmitFailure::InvalidRenderTarget;
                        }
                    }
                    currentPipeline = {};
                    ops.emplace_back(pass);
                }
                else if constexpr (std::is_same_v<T, EndRenderPassCommand>)
                {
                    currentPipeline = {};
                }
                else if constexpr (std::is_same_v<T, SetPipelineCommand>)
                {
                    auto* pipeline = m_NativeOwner->ResolvePipeline(
                        m_Pipelines.NativeToken(cmd.pipeline));
                    if (!pipeline)
                    {
                        failure = GraphicsSubmitFailure::UnknownResource;
                        return;
                    }
                    currentPipeline = cmd.pipeline;
                    ops.emplace_back(NativeSetPipeline{pipeline});
                }
                else if constexpr (std::is_same_v<T, SetBindingSetCommand>)
                {
                    const auto resolved =
                        ResolveNativeBindingSrb(currentPipeline, cmd.bindingSet);
                    if (!resolved.success || !resolved.srb)
                    {
                        failure = GraphicsSubmitFailure::BindingResolveFailed;
                        return;
                    }
                    ops.emplace_back(NativeCommitBindings{resolved.srb});
                }
                else if constexpr (std::is_same_v<T, SetVertexBufferCommand>)
                {
                    auto* buffer = m_NativeOwner->ResolveBuffer(
                        m_Buffers.NativeToken(cmd.buffer));
                    if (!buffer)
                    {
                        failure = GraphicsSubmitFailure::UnknownResource;
                        return;
                    }
                    ops.emplace_back(
                        NativeSetVertexBuffer{cmd.slot, buffer, cmd.offsetBytes});
                }
                else if constexpr (std::is_same_v<T, SetIndexBufferCommand>)
                {
                    auto* buffer = m_NativeOwner->ResolveBuffer(
                        m_Buffers.NativeToken(cmd.buffer));
                    if (!buffer)
                    {
                        failure = GraphicsSubmitFailure::UnknownResource;
                        return;
                    }
                    indexType = ToNativeIndexType(cmd.format);
                    ops.emplace_back(
                        NativeSetIndexBuffer{buffer, cmd.offsetBytes});
                }
                else if constexpr (std::is_same_v<T, DrawIndexedCommand>)
                {
                    ops.emplace_back(NativeDrawIndexed{cmd.args, indexType});
                }
                else
                {
                    ops.emplace_back(cmd);
                }
            },
            command);
        if (failure != GraphicsSubmitFailure::None)
        {
            m_LastSubmitFailure = failure;
            return false;
        }
    }

    auto* ctx = m_Runtime->Context();
    constexpr auto kTransition =
        ::Diligent::RESOURCE_STATE_TRANSITION_MODE_TRANSITION;
    for (const auto& op : ops)
    {
        std::visit(
            [&](const auto& native)
            {
                using T = std::decay_t<decltype(native)>;
                if constexpr (std::is_same_v<T, NativeBeginPass>)
                {
                    ctx->SetRenderTargets(
                        native.rtvCount,
                        native.rtvCount != 0u
                            ? const_cast<::Diligent::ITextureView**>(
                                  native.rtvs.data())
                            : nullptr,
                        native.dsv,
                        kTransition);
                    for (std::uint32_t i = 0; i < native.rtvCount; ++i)
                    {
                        if (native.clearColor[i])
                        {
                            ctx->ClearRenderTarget(
                                native.rtvs[i],
                                native.clearValues[i].data(),
                                kTransition);
                        }
                    }
                    if (native.dsv && native.clearDepth)
                    {
                        ctx->ClearDepthStencil(
                            native.dsv,
                            ::Diligent::CLEAR_DEPTH_FLAG |
                                ::Diligent::CLEAR_STENCIL_FLAG,
                            native.depthValue,
                            native.stencilValue,
                            kTransition);
                    }
                }
                else if constexpr (std::is_same_v<T, NativeSetPipeline>)
                {
                    ctx->SetPipelineState(native.pipeline);
                }
                else if constexpr (std::is_same_v<T, NativeCommitBindings>)
                {
                    ctx->CommitShaderResources(native.srb, kTransition);
                }
                else if constexpr (std::is_same_v<T, NativeSetVertexBuffer>)
                {
                    ::Diligent::IBuffer* buffers[] = {native.buffer};
                    const ::Diligent::Uint64 offsets[] = {native.offset};
                    ctx->SetVertexBuffers(
                        native.slot,
                        1u,
                        buffers,
                        offsets,
                        kTransition,
                        ::Diligent::SET_VERTEX_BUFFERS_FLAG_NONE);
                }
                else if constexpr (std::is_same_v<T, NativeSetIndexBuffer>)
                {
                    ctx->SetIndexBuffer(native.buffer, native.offset, kTransition);
                }
                else if constexpr (std::is_same_v<T, SetViewportCommand>)
                {
                    const ::Diligent::Viewport viewport{
                        native.viewport.x,
                        native.viewport.y,
                        native.viewport.width,
                        native.viewport.height,
                        native.viewport.minDepth,
                        native.viewport.maxDepth};
                    ctx->SetViewports(1u, &viewport, 0u, 0u);
                }
                else if constexpr (std::is_same_v<T, SetScissorCommand>)
                {
                    const ::Diligent::Rect rect{
                        native.scissor.x,
                        native.scissor.y,
                        native.scissor.x +
                            static_cast<std::int32_t>(native.scissor.width),
                        native.scissor.y +
                            static_cast<std::int32_t>(native.scissor.height)};
                    ctx->SetScissorRects(1u, &rect, 0u, 0u);
                }
                else if constexpr (std::is_same_v<T, DrawCommand>)
                {
                    ::Diligent::DrawAttribs attribs{};
                    attribs.NumVertices = native.args.vertexCount;
                    attribs.NumInstances = native.args.instanceCount;
                    attribs.StartVertexLocation = native.args.firstVertex;
                    attribs.FirstInstanceLocation = native.args.firstInstance;
                    ctx->Draw(attribs);
                }
                else if constexpr (std::is_same_v<T, NativeDrawIndexed>)
                {
                    ::Diligent::DrawIndexedAttribs attribs{};
                    attribs.NumIndices = native.args.indexCount;
                    attribs.IndexType = native.indexType;
                    attribs.NumInstances = native.args.instanceCount;
                    attribs.FirstIndexLocation = native.args.firstIndex;
                    // Diligent stores the vertex offset unsigned and hands it
                    // to the API as the signed value it started as.
                    attribs.BaseVertex =
                        static_cast<::Diligent::Uint32>(native.args.baseVertex);
                    attribs.FirstInstanceLocation = native.args.firstInstance;
                    ctx->DrawIndexed(attribs);
                }
            },
            op);
    }

    m_LastSubmitFailure = GraphicsSubmitFailure::None;
    return true;
}

} // namespace SagaEngine::Graphics::Backends::Diligent
