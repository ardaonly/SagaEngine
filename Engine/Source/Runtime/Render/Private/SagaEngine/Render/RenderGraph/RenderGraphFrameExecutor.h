// SPDX-License-Identifier: MPL-2.0
/// @file RenderGraphFrameExecutor.h
/// @brief Private frame lifecycle wrapper for RenderGraph execution.

#pragma once

#include "SagaEngine/Graphics/Backend/GraphicsBackend.h"
#include "SagaEngine/Graphics/Commands/GraphicsCommandList.h"
#include "SagaEngine/Graphics/Descs/ResourceDescs.h"
#include "SagaEngine/Render/RenderGraph/RenderGraph.h"

#include <cstdint>
#include <string>
#include <vector>

namespace SagaEngine::Render::RG
{

enum class RGFrameExecutionSkipReason : std::uint8_t
{
    None = 0,
    InvalidFrame,
    GraphNotCompiled,
    InvalidCompile,
    CompiledStateInvalidated,
    CommandListNotClosed,
    SubmitFailed,
    /// A graph texture could not be created, or follows the swapchain while
    /// the backend has none. The frame is not opened.
    TextureCreateFailed,
};

struct RGFrameExecutionDesc
{
    bool frameValid = true;
    /// The caller has already opened the backend frame and will end it.
    /// The executor then records and submits only, so the graph's work lands
    /// after whatever the caller drew earlier in the same frame.
    bool frameAlreadyOpen = false;
};

struct RGFrameExecutionResult
{
    bool attempted = false;
    bool submitted = false;
    RGFrameExecutionSkipReason skipReason =
        RGFrameExecutionSkipReason::GraphNotCompiled;
    std::uint32_t executedPassCount = 0;
    /// Commands the passes tried to record that the list refused.
    std::uint32_t rejectedCommandCount = 0;
    Graphics::GraphicsCommandError lastCommandError =
        Graphics::GraphicsCommandError::None;
    /// Texture lookups for resources a pass did not declare.
    std::uint32_t rejectedResourceAccessCount = 0;
    /// The graph texture that stopped the frame with TextureCreateFailed.
    RGResourceId failedTexture = RGResourceId::kInvalid;
};

/// Runs one frame: gives every graph texture a real texture, opens the frame
/// on the backend, lets every pass record into one command list, submits that
/// list and ends the frame. With RGFrameExecutionDesc::frameAlreadyOpen the
/// frame belongs to the caller and only the record and submit happen. The
/// list is kept between frames so its memory is reused.
///
/// Textures come from a pool owned by the executor. A texture is reused by a
/// later frame that asks for the same size, format and usage (a persistent
/// texture also needs the same name, so its contents carry over). A pooled
/// texture no frame used for kMaxIdleFrames frames is destroyed, and when the
/// swapchain changes size every texture that follows it is destroyed at once.
/// Two textures of one frame never share a pooled texture. An imported
/// texture is used as handed in and never enters the pool. The owner calls
/// ReleasePooledTextures before shutting the backend down.
class RenderGraphFrameExecutor
{
public:
    static constexpr std::uint64_t kMaxIdleFrames = 3u;

    [[nodiscard]] RGFrameExecutionResult Execute(
        RenderGraph& graph,
        Graphics::IGraphicsBackend& backend,
        const RGFrameExecutionDesc& desc = {});

    /// Destroys every pooled texture on @p backend.
    void ReleasePooledTextures(Graphics::IGraphicsBackend& backend);

    /// Commands recorded by the last executed frame.
    [[nodiscard]] const Graphics::GraphicsCommandList& LastCommands()
        const noexcept
    {
        return m_commands;
    }

    /// Textures the pool holds right now, used or idle.
    [[nodiscard]] std::uint32_t PooledTextureCount() const noexcept
    {
        return static_cast<std::uint32_t>(m_pool.size());
    }

private:
    struct PooledTexture
    {
        Graphics::TextureDesc desc{};
        RGLifetime lifetime = RGLifetime::Transient;
        bool matchSwapchain = false;
        Graphics::TextureHandle handle{};
        std::uint64_t lastUsedFrame = 0;
        bool usedThisFrame = false;
    };

    /// Gives every texture the compiled graph uses a real texture. Returns
    /// the id that failed, or kInvalid when all resolved.
    [[nodiscard]] RGResourceId ResolveTextures(
        const RenderGraph& graph,
        Graphics::IGraphicsBackend& backend);
    [[nodiscard]] Graphics::TextureHandle AcquireTexture(
        const RGTextureUse& use,
        Graphics::GraphicsExtent swapchainExtent,
        Graphics::IGraphicsBackend& backend);
    void DestroyIdleTextures(Graphics::IGraphicsBackend& backend);

    Graphics::GraphicsCommandList m_commands;
    RGResolvedResources m_resources;
    std::vector<RGTextureUse> m_textureUses;
    std::vector<PooledTexture> m_pool;
    Graphics::GraphicsExtent m_swapchainExtent{};
    std::uint64_t m_frame = 0;
};

} // namespace SagaEngine::Render::RG
