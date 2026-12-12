// SPDX-License-Identifier: MPL-2.0
/// @file RGPassContext.h
/// @brief What a render-graph pass receives while it executes.

#pragma once

#include "SagaEngine/Graphics/Commands/GraphicsCommandList.h"
#include "SagaEngine/Graphics/Handles/GraphicsHandle.h"

#include <cstdint>
#include <string_view>

namespace SagaEngine::Render::RG
{

/// Execution context handed to one pass callback.
///
/// The context is owned by RenderGraph and lives only for the duration of
/// the callback, so passes must not store it. It deliberately exposes no
/// backend object: passes record GPU work into the frame's SagaGraphics
/// command list, never through a native device, context or the whole
/// graphics backend. The list is shared by every pass of the frame and is
/// submitted once after the last pass, so a pass must close every render
/// pass it opens.
class RGPassContext
{
public:
    RGPassContext(std::string_view passName,
                  std::uint32_t executionIndex,
                  Graphics::GraphicsCommandList& commands,
                  Graphics::TextureHandle swapchainTexture) noexcept
        : m_passName(passName)
        , m_executionIndex(executionIndex)
        , m_commands(&commands)
        , m_swapchainTexture(swapchainTexture)
    {
    }

    RGPassContext(const RGPassContext&) = delete;
    RGPassContext& operator=(const RGPassContext&) = delete;

    /// Debug name the pass was added with.
    [[nodiscard]] std::string_view PassName() const noexcept
    {
        return m_passName;
    }

    /// Zero-based position of this pass in the compiled execution order.
    [[nodiscard]] std::uint32_t ExecutionIndex() const noexcept
    {
        return m_executionIndex;
    }

    /// The frame's command list. Draws recorded here run when the frame's
    /// list is submitted, in pass execution order.
    [[nodiscard]] Graphics::GraphicsCommandList& Commands() noexcept
    {
        return *m_commands;
    }

    /// Current swapchain image, or an invalid handle when the frame has no
    /// swapchain (headless or offscreen).
    [[nodiscard]] Graphics::TextureHandle SwapchainTexture() const noexcept
    {
        return m_swapchainTexture;
    }

private:
    std::string_view                m_passName;
    std::uint32_t                   m_executionIndex = 0;
    Graphics::GraphicsCommandList*  m_commands = nullptr;
    Graphics::TextureHandle         m_swapchainTexture{};
};

} // namespace SagaEngine::Render::RG
