// SPDX-License-Identifier: MPL-2.0
/// @file RenderGraphFrameExecutor.cpp
/// @brief Private frame lifecycle wrapper for RenderGraph execution.

#include "SagaEngine/Render/RenderGraph/RenderGraphFrameExecutor.h"

#include "SagaEngine/Graphics/Backend/GraphicsBackend.h"

namespace SagaEngine::Render::RG
{

RGFrameExecutionResult RenderGraphFrameExecutor::Execute(
    RenderGraph& graph,
    Graphics::IGraphicsBackend& backend,
    const RGFrameExecutionDesc& desc)
{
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

    backend.BeginFrame();
    m_commands.Reset();
    graph.Execute(m_commands, backend.GetSwapchainTexture());
    const auto& execution = graph.GetLastExecutionSnapshot();
    result.executedPassCount = execution.executedPassCount;

    // A pass that leaves a render pass open makes Close fail; nothing from
    // the frame is submitted then.
    const bool closed = execution.executed && m_commands.Close();
    const bool submitted = closed && backend.Submit(m_commands);
    backend.EndFrame();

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

} // namespace SagaEngine::Render::RG
