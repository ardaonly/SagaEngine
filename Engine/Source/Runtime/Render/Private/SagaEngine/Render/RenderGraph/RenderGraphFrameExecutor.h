// SPDX-License-Identifier: MPL-2.0
/// @file RenderGraphFrameExecutor.h
/// @brief Private frame lifecycle wrapper for RenderGraph execution.

#pragma once

#include "SagaEngine/Graphics/Commands/GraphicsCommandList.h"
#include "SagaEngine/Render/RenderGraph/RenderGraph.h"

#include <cstdint>

namespace SagaEngine::Graphics
{
class IGraphicsBackend;
}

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
};

struct RGFrameExecutionDesc
{
    bool frameValid = true;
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
};

/// Runs one frame: opens it on the backend, lets every pass record into one
/// command list, submits that list and ends the frame. The list is kept
/// between frames so its memory is reused.
class RenderGraphFrameExecutor
{
public:
    [[nodiscard]] RGFrameExecutionResult Execute(
        RenderGraph& graph,
        Graphics::IGraphicsBackend& backend,
        const RGFrameExecutionDesc& desc = {});

    /// Commands recorded by the last executed frame.
    [[nodiscard]] const Graphics::GraphicsCommandList& LastCommands()
        const noexcept
    {
        return m_commands;
    }

private:
    Graphics::GraphicsCommandList m_commands;
};

} // namespace SagaEngine::Render::RG
