// SPDX-License-Identifier: MPL-2.0
/// @file RenderGraphFrameExecutor.cpp
/// @brief Private frame lifecycle wrapper for RenderGraph execution.

#include "SagaEngine/Render/RenderGraph/RenderGraphFrameExecutor.h"

#include "SagaEngine/Core/Profiling/ProfilerMacros.h"

#include <vector>

namespace SagaEngine::Render::RG
{

namespace
{

[[nodiscard]] bool SameTexture(
    const Graphics::TextureDesc& lhs,
    const Graphics::TextureDesc& rhs) noexcept
{
    return lhs.width == rhs.width && lhs.height == rhs.height &&
           lhs.depth == rhs.depth && lhs.mipLevels == rhs.mipLevels &&
           lhs.arrayLayers == rhs.arrayLayers && lhs.format == rhs.format &&
           lhs.dimension == rhs.dimension && lhs.usage == rhs.usage;
}

/// The texture a graph desc asks for this frame. A color texture that a pass
/// reads is also sampled; a depth texture that a pass reads is read as depth
/// by that pass, so it stays a depth target only.
[[nodiscard]] Graphics::TextureDesc ConcreteDesc(
    const RGTextureUse& use,
    Graphics::GraphicsExtent swapchainExtent)
{
    Graphics::TextureDesc desc;
    desc.debugName = use.desc.debugName;
    const bool matchSwapchain =
        use.desc.sizing == RGTextureSizing::MatchSwapchain;
    desc.width = matchSwapchain ? swapchainExtent.width : use.desc.width;
    desc.height = matchSwapchain ? swapchainExtent.height : use.desc.height;
    desc.format = use.desc.format;
    desc.usage = use.desc.usage;
    if (use.read &&
        Graphics::HasFlag(desc.usage, Graphics::TextureUsageFlags::RenderTarget))
    {
        desc.usage = desc.usage | Graphics::TextureUsageFlags::Sampled;
    }
    return desc;
}

} // namespace

RGFrameExecutionResult RenderGraphFrameExecutor::Execute(
    RenderGraph& graph,
    Graphics::IGraphicsBackend& backend,
    const RGFrameExecutionDesc& desc)
{
    SAGA_PROFILE_BLOCK("RenderGraph::Execute");
    RGFrameExecutionResult result{};
    result.attempted = true;

    if (!desc.frameValid)
    {
        result.skipReason = RGFrameExecutionSkipReason::InvalidFrame;
        return result;
    }

    if (graph.IsCompiledStateDirty())
    {
        result.skipReason =
            RGFrameExecutionSkipReason::CompiledStateInvalidated;
        return result;
    }

    if (!graph.HasCompiledState())
    {
        result.skipReason = RGFrameExecutionSkipReason::GraphNotCompiled;
        return result;
    }

    if (!graph.IsCompiledStateValid())
    {
        result.skipReason = RGFrameExecutionSkipReason::InvalidCompile;
        return result;
    }

    result.failedTexture = ResolveTextures(graph, backend);
    if (result.failedTexture != RGResourceId::kInvalid)
    {
        result.skipReason = RGFrameExecutionSkipReason::TextureCreateFailed;
        return result;
    }

    if (!desc.frameAlreadyOpen)
    {
        backend.BeginFrame();
    }
    m_commands.Reset();
    graph.Execute(m_commands, m_resources);
    const auto& execution = graph.GetLastExecutionSnapshot();
    result.executedPassCount = execution.executedPassCount;
    result.rejectedResourceAccessCount =
        execution.rejectedResourceAccessCount;

    // A pass that leaves a render pass open makes Close fail; nothing from
    // the frame is submitted then.
    const bool closed = execution.executed && m_commands.Close();
    const bool submitted = closed && backend.Submit(m_commands);
    if (!desc.frameAlreadyOpen)
    {
        backend.EndFrame();
    }

    const auto commandDiagnostics = m_commands.Diagnostics();
    result.rejectedCommandCount = commandDiagnostics.rejectedCommandCount;
    result.lastCommandError = commandDiagnostics.lastError;
    result.submitted = submitted;
    if (!execution.executed)
    {
        result.skipReason = RGFrameExecutionSkipReason::InvalidCompile;
    }
    else if (!closed)
    {
        result.skipReason = RGFrameExecutionSkipReason::CommandListNotClosed;
    }
    else if (!submitted)
    {
        result.skipReason = RGFrameExecutionSkipReason::SubmitFailed;
    }
    else
    {
        result.skipReason = RGFrameExecutionSkipReason::None;
    }
    return result;
}

void RenderGraphFrameExecutor::ReleasePooledTextures(
    Graphics::IGraphicsBackend& backend)
{
    for (const auto& pooled : m_pool)
    {
        backend.DestroyTexture(pooled.handle);
    }
    m_pool.clear();
    m_resources.Clear();
}

RGResourceId RenderGraphFrameExecutor::ResolveTextures(
    const RenderGraph& graph,
    Graphics::IGraphicsBackend& backend)
{
    ++m_frame;

    // Textures sized from the old swapchain are never right again, so they go
    // now rather than idling out. The backend defers the native destroy until
    // the GPU is done with them.
    const auto extent = backend.GetSwapchainExtent();
    if (extent != m_swapchainExtent)
    {
        m_swapchainExtent = extent;
        std::erase_if(
            m_pool,
            [&backend](const PooledTexture& pooled)
            {
                if (!pooled.matchSwapchain)
                {
                    return false;
                }
                backend.DestroyTexture(pooled.handle);
                return true;
            });
    }

    for (auto& pooled : m_pool)
    {
        pooled.usedThisFrame = false;
    }
    m_resources.Clear();
    graph.CollectCompiledTextureUses(m_textureUses);

    auto failed = RGResourceId::kInvalid;
    for (const auto& use : m_textureUses)
    {
        if (use.importedTexture.IsValid())
        {
            m_resources.SetTexture(use.id, use.importedTexture);
            continue;
        }
        const auto texture = use.importedSwapchain
                                 ? backend.GetSwapchainTexture()
                                 : AcquireTexture(use, extent, backend);
        if (!use.importedSwapchain && !texture.IsValid())
        {
            failed = use.id;
            break;
        }
        m_resources.SetTexture(use.id, texture);
    }

    DestroyIdleTextures(backend);
    return failed;
}

Graphics::TextureHandle RenderGraphFrameExecutor::AcquireTexture(
    const RGTextureUse& use,
    Graphics::GraphicsExtent swapchainExtent,
    Graphics::IGraphicsBackend& backend)
{
    const bool matchSwapchain =
        use.desc.sizing == RGTextureSizing::MatchSwapchain;
    if (matchSwapchain &&
        (swapchainExtent.width == 0u || swapchainExtent.height == 0u))
    {
        return {};
    }

    const auto desc = ConcreteDesc(use, swapchainExtent);
    const bool persistent = use.desc.lifetime == RGLifetime::Persistent;
    for (auto& pooled : m_pool)
    {
        if (!pooled.usedThisFrame && pooled.lifetime == use.desc.lifetime &&
            SameTexture(pooled.desc, desc) &&
            (!persistent || pooled.desc.debugName == desc.debugName))
        {
            pooled.usedThisFrame = true;
            pooled.lastUsedFrame = m_frame;
            return pooled.handle;
        }
    }

    const auto handle = backend.CreateTexture(desc);
    if (!handle.IsValid())
    {
        return {};
    }
    m_pool.push_back(
        {desc, use.desc.lifetime, matchSwapchain, handle, m_frame, true});
    return handle;
}

void RenderGraphFrameExecutor::DestroyIdleTextures(
    Graphics::IGraphicsBackend& backend)
{
    std::erase_if(
        m_pool,
        [&](const PooledTexture& pooled)
        {
            if (pooled.usedThisFrame ||
                m_frame - pooled.lastUsedFrame < kMaxIdleFrames)
            {
                return false;
            }
            backend.DestroyTexture(pooled.handle);
            return true;
        });
}

} // namespace SagaEngine::Render::RG
