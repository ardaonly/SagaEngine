// SPDX-License-Identifier: MPL-2.0
/// @file GraphicsCommandList.h
/// @brief Backend-neutral recorded draw commands for one frame.

#pragma once

#include "SagaEngine/Graphics/Handles/GraphicsHandle.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <variant>
#include <vector>

namespace SagaEngine::Graphics
{

inline constexpr std::uint32_t kMaxColorAttachments = 8u;

enum class GraphicsLoadOp : std::uint8_t
{
    Load = 0,
    Clear,
    DontCare,
};

enum class GraphicsStoreOp : std::uint8_t
{
    Store = 0,
    DontCare,
};

enum class GraphicsIndexFormat : std::uint8_t
{
    Uint32 = 0,
    Uint16,
};

/// One color target of a pass: one mip of one layer of the texture. A cube
/// face is a layer, in the order +X, -X, +Y, -Y, +Z, -Z. The swapchain has
/// only mip 0 of layer 0.
struct GraphicsColorAttachment
{
    TextureHandle target{};
    GraphicsLoadOp load = GraphicsLoadOp::Load;
    GraphicsStoreOp store = GraphicsStoreOp::Store;
    std::array<float, 4> clearColor{0.0f, 0.0f, 0.0f, 1.0f};
    std::uint16_t mipLevel = 0;
    std::uint16_t arrayLayer = 0;
};

/// The depth target of a pass: one layer of the texture, which is the only
/// layer unless the texture is a 2D array. The swapchain has only layer 0.
struct GraphicsDepthAttachment
{
    TextureHandle target{};
    GraphicsLoadOp load = GraphicsLoadOp::Load;
    GraphicsStoreOp store = GraphicsStoreOp::Store;
    float clearDepth = 1.0f;
    std::uint8_t clearStencil = 0;
    std::uint16_t arrayLayer = 0;
};

/// Targets of one render pass. Clearing is a load operation of the pass, not a
/// separate command. A depth attachment with an invalid target means no depth.
struct GraphicsRenderPassDesc
{
    std::array<GraphicsColorAttachment, kMaxColorAttachments> colors{};
    std::uint32_t colorCount = 0;
    GraphicsDepthAttachment depth{};
};

struct GraphicsViewport
{
    float x = 0.0f;
    float y = 0.0f;
    float width = 0.0f;
    float height = 0.0f;
    float minDepth = 0.0f;
    float maxDepth = 1.0f;
};

struct GraphicsScissor
{
    std::int32_t x = 0;
    std::int32_t y = 0;
    std::uint32_t width = 0;
    std::uint32_t height = 0;
};

struct GraphicsDrawArgs
{
    std::uint32_t vertexCount = 0;
    std::uint32_t instanceCount = 1;
    std::uint32_t firstVertex = 0;
    std::uint32_t firstInstance = 0;
};

struct GraphicsDrawIndexedArgs
{
    std::uint32_t indexCount = 0;
    std::uint32_t instanceCount = 1;
    std::uint32_t firstIndex = 0;
    std::int32_t baseVertex = 0;
    std::uint32_t firstInstance = 0;
};

struct BeginRenderPassCommand
{
    std::uint32_t passIndex = 0;
};

struct EndRenderPassCommand
{
};

struct SetPipelineCommand
{
    PipelineHandle pipeline{};
};

struct SetBindingSetCommand
{
    BindingSetHandle bindingSet{};
};

/// Inline constants for one InlineConstants slot of the bound binding set.
/// The bytes live in the list; GraphicsCommandList::ConstantBytes reads them.
struct SetConstantsCommand
{
    std::uint32_t slot = 0;
    std::uint32_t byteOffset = 0;
    std::uint32_t byteSize = 0;
};

struct SetVertexBufferCommand
{
    std::uint32_t slot = 0;
    BufferHandle buffer{};
    std::uint64_t offsetBytes = 0;
};

struct SetIndexBufferCommand
{
    BufferHandle buffer{};
    std::uint64_t offsetBytes = 0;
    GraphicsIndexFormat format = GraphicsIndexFormat::Uint32;
};

struct SetViewportCommand
{
    GraphicsViewport viewport{};
};

struct SetScissorCommand
{
    GraphicsScissor scissor{};
};

struct DrawCommand
{
    GraphicsDrawArgs args{};
};

struct DrawIndexedCommand
{
    GraphicsDrawIndexedArgs args{};
};

/// Starts a timed scope. The name lives in the list; read it with
/// GraphicsCommandList::TimingScopeName.
struct BeginTimingScopeCommand
{
    std::uint32_t nameIndex = 0;
};

struct EndTimingScopeCommand
{};

/// Fills mips 1 and up of a texture by filtering down from mip 0.
struct GenerateMipsCommand
{
    TextureHandle texture{};
};

struct BeginComputePassCommand
{
};

struct EndComputePassCommand
{
};

/// Runs the bound compute pipeline over a grid of thread groups.
struct DispatchCommand
{
    std::uint32_t groupCountX = 1;
    std::uint32_t groupCountY = 1;
    std::uint32_t groupCountZ = 1;
};

using GraphicsCommand = std::variant<BeginRenderPassCommand,
                                     EndRenderPassCommand,
                                     SetPipelineCommand,
                                     SetBindingSetCommand,
                                     SetConstantsCommand,
                                     SetVertexBufferCommand,
                                     SetIndexBufferCommand,
                                     SetViewportCommand,
                                     SetScissorCommand,
                                     DrawCommand,
                                     DrawIndexedCommand,
                                     BeginTimingScopeCommand,
                                     EndTimingScopeCommand,
                                     GenerateMipsCommand,
                                     BeginComputePassCommand,
                                     EndComputePassCommand,
                                     DispatchCommand>;

enum class GraphicsCommandError : std::uint8_t
{
    None = 0,
    ListClosed,
    RenderPassNotOpen,
    RenderPassAlreadyOpen,
    RenderPassStillOpen,
    InvalidRenderPass,
    InvalidHandle,
    PipelineNotSet,
    IndexBufferNotSet,
    VertexSlotOutOfRange,
    EmptyDraw,
    InvalidConstants,
    TimingScopeInRenderPass,
    TimingScopeAlreadyOpen,
    TimingScopeNotOpen,
    TimingScopeStillOpen,
    InvalidTimingScope,
    MipGenerationInRenderPass,
    /// A drawing command, or EndRenderPass, inside a compute pass.
    ComputePassOpen,
    /// Dispatch or EndComputePass outside a compute pass.
    ComputePassNotOpen,
    /// A dispatch with no thread groups.
    EmptyDispatch,
};

struct GraphicsCommandListDiagnostics
{
    GraphicsCommandError lastError = GraphicsCommandError::None;
    std::uint32_t rejectedCommandCount = 0;
    std::uint32_t passCount = 0;
    std::uint32_t drawCount = 0;
    std::uint32_t indexedDrawCount = 0;
    std::uint32_t constantUpdateCount = 0;
    std::uint64_t constantBytes = 0;
    std::uint32_t timingScopeCount = 0;
    std::uint32_t computePassCount = 0;
    std::uint32_t dispatchCount = 0;
};

/// Records draw and compute work for one frame without touching a GPU. A
/// backend replays a closed list with IGraphicsBackend::Submit. Every
/// recording call checks the command against the list state; a rejected
/// command is not recorded and is counted in Diagnostics(). Pipeline, binding
/// set, constants and buffers are pass state: beginning a pass forgets the
/// previous pass's bindings. Inline constants stay set for every later draw
/// or dispatch of the pass until set again. A compute pass takes a compute
/// pipeline, its binding set and constants, and dispatches; it draws nothing.
/// Only one pass, render or compute, is open at a time.
class GraphicsCommandList final
{
public:
    static constexpr std::uint32_t kMaxVertexBufferSlots = 8u;

    GraphicsCommandList() = default;

    /// Forgets every command and reopens the list, keeping its memory.
    void Reset() noexcept;

    [[nodiscard]] bool BeginRenderPass(const GraphicsRenderPassDesc& desc);
    [[nodiscard]] bool EndRenderPass();
    [[nodiscard]] bool SetPipeline(PipelineHandle pipeline);
    [[nodiscard]] bool SetBindingSet(BindingSetHandle bindingSet);
    /// Copies `data` into the list for the InlineConstants slot `slot`. The
    /// size must be a nonzero multiple of 16 bytes and at most 8 KB, and must
    /// match the slot's declared size when the list is submitted.
    [[nodiscard]] bool SetConstants(
        std::uint32_t slot,
        std::span<const std::byte> data);
    /// Copies one trivially copyable value, such as a shader-side struct.
    template <typename T>
        requires(std::is_trivially_copyable_v<T> &&
                 !std::is_convertible_v<const T&, std::span<const std::byte>>)
    [[nodiscard]] bool SetConstants(std::uint32_t slot, const T& value)
    {
        return SetConstants(
            slot,
            std::span<const std::byte>(std::as_bytes(std::span<const T, 1>(&value, 1))));
    }
    [[nodiscard]] bool SetVertexBuffer(
        BufferHandle buffer,
        std::uint32_t slot = 0,
        std::uint64_t offsetBytes = 0);
    [[nodiscard]] bool SetIndexBuffer(
        BufferHandle buffer,
        GraphicsIndexFormat format = GraphicsIndexFormat::Uint32,
        std::uint64_t offsetBytes = 0);
    [[nodiscard]] bool SetViewport(const GraphicsViewport& viewport);
    [[nodiscard]] bool SetScissor(const GraphicsScissor& scissor);
    [[nodiscard]] bool Draw(const GraphicsDrawArgs& args);
    [[nodiscard]] bool DrawIndexed(const GraphicsDrawIndexedArgs& args);

    /// Opens a timed scope: the backend measures the GPU time of everything
    /// recorded until EndTimingScope and reports it under `name`. Scopes sit
    /// outside render passes and do not nest. The name must not be empty.
    /// A scope closed with nothing recorded in it is dropped.
    [[nodiscard]] bool BeginTimingScope(std::string_view name);
    [[nodiscard]] bool EndTimingScope();

    /// Fills mips 1 and up of `texture` from mip 0, outside render passes.
    /// The texture must be a sampled render target with more than one mip;
    /// the submit checks that.
    [[nodiscard]] bool GenerateMips(TextureHandle texture);

    /// Opens a compute pass. Set a compute pipeline in it, then its binding
    /// set and constants, then dispatch. Writes to storage textures are seen
    /// by every later dispatch and pass.
    [[nodiscard]] bool BeginComputePass();
    [[nodiscard]] bool EndComputePass();
    /// Runs the compute pipeline over groupCountX x Y x Z thread groups, each
    /// as large as the shader's numthreads.
    [[nodiscard]] bool Dispatch(std::uint32_t groupCountX,
                                std::uint32_t groupCountY = 1u,
                                std::uint32_t groupCountZ = 1u);

    /// Ends recording. Fails while a render or compute pass or a timed scope
    /// is still open.
    [[nodiscard]] bool Close();

    [[nodiscard]] bool IsClosed() const noexcept;
    [[nodiscard]] bool IsRenderPassOpen() const noexcept;
    [[nodiscard]] bool IsComputePassOpen() const noexcept;
    [[nodiscard]] bool IsTimingScopeOpen() const noexcept;
    [[nodiscard]] std::span<const GraphicsCommand> Commands() const noexcept;
    [[nodiscard]] std::span<const GraphicsRenderPassDesc> RenderPasses()
        const noexcept;
    [[nodiscard]] std::span<const std::byte> ConstantBytes(
        const SetConstantsCommand& command) const noexcept;
    /// Empty for a command that did not come from this list.
    [[nodiscard]] std::string_view TimingScopeName(
        const BeginTimingScopeCommand& command) const noexcept;
    [[nodiscard]] GraphicsCommandListDiagnostics Diagnostics() const noexcept;

private:
    [[nodiscard]] bool Reject(GraphicsCommandError error) noexcept;
    [[nodiscard]] bool RequireOpen() noexcept;
    [[nodiscard]] bool RequirePassOpen() noexcept;
    [[nodiscard]] bool RequireAnyPassOpen() noexcept;

    std::vector<GraphicsCommand> m_commands;
    std::vector<GraphicsRenderPassDesc> m_passes;
    std::vector<std::byte> m_constantBytes;
    std::vector<std::string> m_timingScopeNames;
    GraphicsCommandListDiagnostics m_diagnostics{};
    bool m_closed = false;
    bool m_passOpen = false;
    bool m_computePassOpen = false;
    bool m_timingScopeOpen = false;
    bool m_pipelineSet = false;
    bool m_indexBufferSet = false;
};

} // namespace SagaEngine::Graphics
