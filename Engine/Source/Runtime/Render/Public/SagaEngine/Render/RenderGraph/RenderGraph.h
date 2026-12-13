// SPDX-License-Identifier: MPL-2.0
/// @file RenderGraph.h
/// @brief Front-end API for building and executing a render graph each frame.

#pragma once

#include "SagaEngine/Render/RenderGraph/RGTypes.h"
#include "SagaEngine/Render/RenderGraph/RGPass.h"

#include <functional>
#include <string>
#include <vector>

namespace SagaEngine::Render::RG
{

enum class RGDiagnosticCode : std::uint8_t
{
    None = 0,
    EmptyPassName,
    InvalidResourceId,
    ReadBeforeWrite,
    DuplicateWriter,
    MissingOutputProducer,
    CycleDetected,
    EmptyResourceName,
    InvalidTextureDesc,
    InvalidBufferDesc,
    DuplicatePassName,
    DuplicatePassResourceUsage,
    PassReadsAndWritesSameResource,
    CompiledStateInvalidated,
};

struct RGDiagnostic
{
    RGDiagnosticCode code = RGDiagnosticCode::None;
    std::uint32_t passIndex = 0;
    std::string passName;
    RGResourceId resource = RGResourceId::kInvalid;
};

struct RGCompileSnapshot
{
    bool valid = false;
    std::uint32_t passCount = 0;
    std::uint32_t resourceCount = 0;
    std::uint32_t compiledPassCount = 0;
    std::vector<RGDiagnostic> diagnostics;
    std::string deterministicDump;
};

enum class RGExecutionSkipReason : std::uint8_t
{
    None = 0,
    GraphNotCompiled,
    InvalidCompile,
    CompiledStateInvalidated,
};

struct RGExecutionSnapshot
{
    bool attempted = false;
    bool executed = false;
    bool validCompile = false;
    RGExecutionSkipReason skipReason = RGExecutionSkipReason::GraphNotCompiled;
    std::uint32_t executedPassCount = 0;
    /// RGPassContext::Texture calls for resources the pass did not declare.
    std::uint32_t rejectedResourceAccessCount = 0;
    std::vector<std::string> passOrder;
};

/// One texture that a compiled pass uses, as the frame executor sees it.
struct RGTextureUse
{
    RGResourceId id = RGResourceId::kInvalid;
    RGTextureDesc desc{};
    /// The swapchain image imported with RenderGraph::ImportSwapchain.
    bool importedSwapchain = false;
    /// The texture handed in with RenderGraph::ImportTexture; invalid for
    /// every other resource.
    Graphics::TextureHandle importedTexture{};
    /// Some compiled pass lists the texture as an input.
    bool read = false;
};

/// Per-frame render graph.  Users add passes + virtual resources, then
/// call Compile() + Execute().  Designed for rebuild every frame.
class RenderGraph
{
public:
    RenderGraph() = default;

    /// Reset for a new frame.
    void Clear();

    /// Register a virtual texture resource. Returns its handle.
    [[nodiscard]] RGResourceId AddTexture(const RGTextureDesc& desc);

    /// Register a virtual buffer resource. Returns its handle.
    [[nodiscard]] RGResourceId AddBuffer(const RGBufferDesc& desc);

    /// The frame's swapchain image as a graph resource. Unlike other
    /// resources it exists before any pass, so a pass may read it without a
    /// producer. Calling it again in the same graph returns the same id.
    [[nodiscard]] RGResourceId ImportSwapchain();

    /// A texture the caller owns and fills outside the graph, for example
    /// one that passes not yet in the graph draw into. Like the swapchain it
    /// may be read without a producer, and the frame executor neither
    /// creates nor destroys it. Importing the same texture again in the same
    /// graph returns the same id, the swapchain handle is the same as
    /// ImportSwapchain, and an invalid handle returns kInvalid.
    [[nodiscard]] RGResourceId ImportTexture(const std::string& debugName,
                                             Graphics::TextureHandle texture);

    /// Add a pass. The execute callback will be invoked at the right time.
    void AddPass(const std::string& name,
                 std::vector<RGResourceUsage> inputs,
                 std::vector<RGResourceUsage> outputs,
                 std::function<void(RGPassContext&)> execute);

    /// Add a dependency-free pass. This is a convenience for tests and
    /// graph-level utility passes; resource-producing passes should use the
    /// full overload with explicit inputs and outputs.
    void AddPass(const std::string& name,
                 std::function<void(RGPassContext&)> execute);

    /// Compile the graph into execution order.
    [[nodiscard]] bool Compile();

    /// Run the compiled passes in order. Each pass receives a context that
    /// lives only for its callback and records into @p commands. The caller
    /// owns the list and submits it after Execute returns. @p resources holds
    /// the real textures the passes reach through RGPassContext::Texture.
    void Execute(Graphics::GraphicsCommandList& commands,
                 const RGResolvedResources& resources = {});

    /// Fills @p out with every texture the compiled passes use, in resource
    /// id order. Empty unless the compiled state is valid.
    void CollectCompiledTextureUses(std::vector<RGTextureUse>& out) const;

    [[nodiscard]] const RGCompileSnapshot& GetLastCompileSnapshot()
        const noexcept
    {
        return m_lastCompileSnapshot;
    }

    [[nodiscard]] const RGExecutionSnapshot& GetLastExecutionSnapshot()
        const noexcept
    {
        return m_lastExecutionSnapshot;
    }

    [[nodiscard]] std::string DumpLastCompile() const
    {
        return m_lastCompileSnapshot.deterministicDump;
    }

    [[nodiscard]] bool HasCompiledState() const noexcept
    {
        return m_compileAttempted && !m_compiledStateDirty;
    }

    [[nodiscard]] bool IsCompiledStateValid() const noexcept
    {
        return HasCompiledState() && m_compiledValid;
    }

    [[nodiscard]] bool IsCompiledStateDirty() const noexcept
    {
        return m_compiledStateDirty;
    }

    [[nodiscard]] std::uint32_t PassCount() const noexcept
    {
        return static_cast<std::uint32_t>(m_passes.size());
    }

    [[nodiscard]] std::uint32_t ResourceCount() const noexcept
    {
        return static_cast<std::uint32_t>(m_resourceRecords.size());
    }

private:
    enum class ResourceRecordKind : std::uint8_t
    {
        Texture = 0,
        Buffer,
        ImportedSwapchain,
        ImportedTexture,
    };

    struct ResourceRecord
    {
        RGResourceId id = RGResourceId::kInvalid;
        ResourceRecordKind kind = ResourceRecordKind::Texture;
        std::uint32_t descIndex = 0;
        std::string debugName;
        Graphics::TextureHandle imported{};
    };

    [[nodiscard]] std::vector<RGDiagnostic> ValidateGraph() const;
    [[nodiscard]] bool ResourceExists(RGResourceId id) const noexcept;
    [[nodiscard]] bool IsImported(RGResourceId id) const noexcept;
    [[nodiscard]] static bool IsValidTextureDesc(
        const RGTextureDesc& desc) noexcept;
    [[nodiscard]] std::string BuildDeterministicDump() const;
    void InvalidateCompiledStateForMutation();

    std::vector<RGPass>        m_passes;
    std::vector<RGPass*>       m_compiledPasses;
    std::vector<RGTextureDesc> m_textures;
    std::vector<RGBufferDesc>  m_buffers;
    std::vector<ResourceRecord> m_resourceRecords;
    std::uint32_t              m_nextResourceId = 1;
    RGResourceId               m_swapchainId = RGResourceId::kInvalid;
    bool                       m_compiledValid = false;
    bool                       m_compileAttempted = false;
    bool                       m_compiledStateDirty = false;
    RGCompileSnapshot          m_lastCompileSnapshot{};
    RGExecutionSnapshot        m_lastExecutionSnapshot{};
};

} // namespace SagaEngine::Render::RG
