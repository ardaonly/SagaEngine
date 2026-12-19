// SPDX-License-Identifier: MPL-2.0
/// @file DiligentGraphicsBackendCommands.cpp
/// @brief Replays a GraphicsCommandList on the Diligent immediate context.

#include "SagaEngine/Graphics/Backends/Diligent/DiligentGraphicsBackend.h"

#include "SagaEngine/Graphics/Backends/Diligent/Runtime/DiligentBindingCache.h"
#include "SagaEngine/Graphics/Backends/Diligent/Runtime/DiligentGpuScopeTimer.h"
#include "SagaEngine/Graphics/Backends/Diligent/Runtime/DiligentGraphicsRuntime.h"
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
#include <optional>
#include <string_view>
#include <type_traits>
#include <utility>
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

struct NativeConstantBind
{
    ::Diligent::IShaderResourceVariable* variable = nullptr;
    Runtime::ConstantSlice slice{};
};

/// Commits the bound set right before a draw, after pointing every inline
/// constant variable at the slice the draw reads.
struct NativeCommitBindings
{
    ::Diligent::IShaderResourceBinding* srb = nullptr;
    std::vector<NativeConstantBind> constants;
};

/// The inline constant slots of the bound set and the slices last set for
/// them in the current pass.
class ConstantBindingState
{
public:
    struct Slot
    {
        std::uint32_t slot = 0;
        std::vector<::Diligent::IShaderResourceVariable*> variables;
    };

    void ResetPass() noexcept
    {
        m_srb = nullptr;
        m_slots.clear();
        m_slices.clear();
        m_dirty = false;
    }

    void Bind(::Diligent::IShaderResourceBinding* srb, std::vector<Slot> slots)
    {
        m_srb = srb;
        m_slots = std::move(slots);
        m_dirty = true;
    }

    void Set(std::uint32_t slot, Runtime::ConstantSlice slice)
    {
        m_dirty = true;
        for (auto& entry : m_slices)
        {
            if (entry.first == slot)
            {
                entry.second = slice;
                return;
            }
        }
        m_slices.emplace_back(slot, slice);
    }

    /// The commit a draw needs, or nothing when the last commit still holds.
    /// The shared validator already proved every slot has its slice.
    [[nodiscard]] std::optional<NativeCommitBindings> TakeCommit()
    {
        if (!m_dirty || !m_srb)
        {
            return std::nullopt;
        }
        m_dirty = false;
        NativeCommitBindings commit{m_srb, {}};
        for (const auto& slot : m_slots)
        {
            for (const auto& [index, slice] : m_slices)
            {
                if (index != slot.slot)
                {
                    continue;
                }
                for (auto* variable : slot.variables)
                {
                    commit.constants.push_back({variable, slice});
                }
            }
        }
        return commit;
    }

private:
    ::Diligent::IShaderResourceBinding* m_srb = nullptr;
    std::vector<Slot> m_slots;
    std::vector<std::pair<std::uint32_t, Runtime::ConstantSlice>> m_slices;
    bool m_dirty = false;
};

/// Finds the shader variables of every inline constant slot in @p layout.
/// A slot that no stage of the pipeline reads is a layout mistake, so it
/// fails instead of being skipped.
[[nodiscard]] bool ResolveConstantSlots(
    ::Diligent::IShaderResourceBinding& srb,
    const GraphicsBindingLayoutDesc& layout,
    std::vector<ConstantBindingState::Slot>& out)
{
    for (const auto& slot : layout.slots)
    {
        if (slot.type != GraphicsBindingType::InlineConstants)
        {
            continue;
        }
        const auto name = GraphicsInlineConstantsName(slot.slot);
        ConstantBindingState::Slot resolved{slot.slot, {}};
        const std::pair<GraphicsShaderStageFlags, ::Diligent::SHADER_TYPE>
            stages[] = {
                {kGraphicsShaderStageVertex, ::Diligent::SHADER_TYPE_VERTEX},
                {kGraphicsShaderStageFragment, ::Diligent::SHADER_TYPE_PIXEL},
                {kGraphicsShaderStageCompute, ::Diligent::SHADER_TYPE_COMPUTE}};
        for (const auto& [flag, type] : stages)
        {
            if ((slot.stages & flag) == 0u)
            {
                continue;
            }
            if (auto* variable = srb.GetVariableByName(type, name.c_str()))
            {
                resolved.variables.push_back(variable);
            }
        }
        if (resolved.variables.empty())
        {
            return false;
        }
        out.push_back(std::move(resolved));
    }
    return true;
}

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

/// The name points into the submitted list, which outlives the replay.
struct NativeBeginTiming
{
    std::string_view name;
};

struct NativeEndTiming
{};

/// Mip generation reads the texture through its shader view.
struct NativeGenerateMips
{
    ::Diligent::ITextureView* srv = nullptr;
};

/// A compute pass begins by letting go of the last render pass's targets,
/// so its storage writes never alias a bound target.
struct NativeBeginCompute
{
};

using NativeOp = std::variant<NativeBeginPass,
                              NativeBeginCompute,
                              DispatchCommand,
                              NativeSetPipeline,
                              NativeCommitBindings,
                              NativeSetVertexBuffer,
                              NativeSetIndexBuffer,
                              SetViewportCommand,
                              SetScissorCommand,
                              DrawCommand,
                              NativeDrawIndexed,
                              NativeBeginTiming,
                              NativeEndTiming,
                              NativeGenerateMips>;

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
        [&](const GraphicsColorAttachment& color) -> ::Diligent::ITextureView*
    {
        if (IsSwapchainTexture(color.target))
        {
            return swapChain ? swapChain->GetCurrentBackBufferRTV() : nullptr;
        }
        return m_NativeOwner->ResolveTextureTarget(
            m_Textures.NativeToken(color.target), color.mipLevel, color.arrayLayer);
    };
    const auto resolveDepthTarget =
        [&](const GraphicsDepthAttachment& depth) -> ::Diligent::ITextureView*
    {
        if (IsSwapchainTexture(depth.target))
        {
            return swapChain ? swapChain->GetDepthBufferDSV() : nullptr;
        }
        // A 2D array has a view for each layer; a plain depth texture has
        // only its default view.
        const auto token = m_Textures.NativeToken(depth.target);
        if (auto* layer = m_NativeOwner->ResolveTextureTarget(token, 0u, depth.arrayLayer))
        {
            return layer;
        }
        auto* texture = m_NativeOwner->ResolveTexture(token);
        return texture && depth.arrayLayer == 0u
                   ? texture->GetDefaultView(::Diligent::TEXTURE_VIEW_DEPTH_STENCIL)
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
    auto& constantRing = m_Runtime->Constants();
    const auto constantMark = constantRing.Position();
    ConstantBindingState binding;
    const auto fail = [&](GraphicsSubmitFailure reason)
    {
        constantRing.Rewind(constantMark);
        m_LastSubmitFailure = reason;
        return false;
    };
    const auto flushBindings = [&]
    {
        if (auto commit = binding.TakeCommit())
        {
            ops.emplace_back(std::move(*commit));
        }
    };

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
                        pass.rtvs[i] = resolveColorTarget(color);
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
                        pass.dsv = resolveDepthTarget(desc.depth);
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
                    binding.ResetPass();
                    ops.emplace_back(pass);
                }
                else if constexpr (std::is_same_v<T, BeginComputePassCommand>)
                {
                    currentPipeline = {};
                    binding.ResetPass();
                    ops.emplace_back(NativeBeginCompute{});
                }
                else if constexpr (
                    std::is_same_v<T, EndRenderPassCommand> ||
                    std::is_same_v<T, EndComputePassCommand>)
                {
                    currentPipeline = {};
                    binding.ResetPass();
                }
                else if constexpr (std::is_same_v<T, DispatchCommand>)
                {
                    flushBindings();
                    ops.emplace_back(cmd);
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
                    const auto set = QueryBindingSet(cmd.bindingSet);
                    const auto layout = QueryBindingLayout(set.layout);
                    std::vector<ConstantBindingState::Slot> slots;
                    if (!ResolveConstantSlots(
                            *resolved.srb, layout.canonicalLayout, slots))
                    {
                        failure = GraphicsSubmitFailure::BindingResolveFailed;
                        return;
                    }
                    binding.Bind(resolved.srb, std::move(slots));
                }
                else if constexpr (std::is_same_v<T, SetConstantsCommand>)
                {
                    const auto slice =
                        constantRing.Allocate(commands.ConstantBytes(cmd));
                    if (!slice.IsValid())
                    {
                        failure = GraphicsSubmitFailure::ConstantUploadOverflow;
                        return;
                    }
                    binding.Set(cmd.slot, slice);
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
                    flushBindings();
                    ops.emplace_back(NativeDrawIndexed{cmd.args, indexType});
                }
                else if constexpr (std::is_same_v<T, DrawCommand>)
                {
                    flushBindings();
                    ops.emplace_back(cmd);
                }
                else if constexpr (std::is_same_v<T, BeginTimingScopeCommand>)
                {
                    ops.emplace_back(NativeBeginTiming{commands.TimingScopeName(cmd)});
                }
                else if constexpr (std::is_same_v<T, EndTimingScopeCommand>)
                {
                    ops.emplace_back(NativeEndTiming{});
                }
                else if constexpr (std::is_same_v<T, GenerateMipsCommand>)
                {
                    auto* srv = m_NativeOwner->ResolveTextureSrv(
                        m_Textures.NativeToken(cmd.texture));
                    if (!srv)
                    {
                        failure = GraphicsSubmitFailure::CannotGenerateMips;
                        return;
                    }
                    ops.emplace_back(NativeGenerateMips{srv});
                }
                else
                {
                    ops.emplace_back(cmd);
                }
            },
            command);
        if (failure != GraphicsSubmitFailure::None)
        {
            return fail(failure);
        }
    }

    auto* ctx = m_Runtime->Context();
    if (!constantRing.Upload(*m_Runtime->Device(), *ctx))
    {
        return fail(GraphicsSubmitFailure::ConstantUploadFailed);
    }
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
                else if constexpr (std::is_same_v<T, NativeBeginCompute>)
                {
                    ctx->SetRenderTargets(0u, nullptr, nullptr, kTransition);
                }
                else if constexpr (std::is_same_v<T, DispatchCommand>)
                {
                    ctx->DispatchCompute(::Diligent::DispatchComputeAttribs{
                        native.groupCountX, native.groupCountY, native.groupCountZ});
                }
                else if constexpr (std::is_same_v<T, NativeSetPipeline>)
                {
                    ctx->SetPipelineState(native.pipeline);
                }
                else if constexpr (std::is_same_v<T, NativeCommitBindings>)
                {
                    for (const auto& constant : native.constants)
                    {
                        constant.variable->SetBufferRange(
                            constantRing.Buffer(constant.slice.chunk),
                            constant.slice.byteOffset,
                            constant.slice.byteSize);
                    }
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
                else if constexpr (std::is_same_v<T, NativeBeginTiming>)
                {
                    m_Runtime->GpuScopeTimer().BeginScope(native.name);
                }
                else if constexpr (std::is_same_v<T, NativeEndTiming>)
                {
                    m_Runtime->GpuScopeTimer().EndScope();
                }
                else if constexpr (std::is_same_v<T, NativeGenerateMips>)
                {
                    // The last pass may still have this texture bound as a
                    // target, so let go of the targets first.
                    ctx->SetRenderTargets(0u, nullptr, nullptr, kTransition);
                    ctx->GenerateMips(native.srv);
                }
            },
            op);
    }

    m_LastSubmitFailure = GraphicsSubmitFailure::None;
    return true;
}

} // namespace SagaEngine::Graphics::Backends::Diligent
