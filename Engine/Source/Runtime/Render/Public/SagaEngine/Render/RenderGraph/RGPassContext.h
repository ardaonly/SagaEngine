// SPDX-License-Identifier: MPL-2.0
/// @file RGPassContext.h
/// @brief What a render-graph pass receives while it executes.

#pragma once

#include "SagaEngine/Graphics/Commands/GraphicsCommandList.h"
#include "SagaEngine/Graphics/Handles/GraphicsHandle.h"
#include "SagaEngine/Render/RenderGraph/RGTypes.h"

#include <cstdint>
#include <span>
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
///
/// A pass reaches real textures only through Texture(), and only for the
/// resources it declared as inputs or outputs. That keeps the declared
/// dependencies the whole truth the graph orders passes by.
class RGPassContext
{
public:
    RGPassContext(std::string_view passName,
                  std::uint32_t executionIndex,
                  Graphics::GraphicsCommandList& commands,
                  std::span<const RGResourceUsage> inputs,
                  std::span<const RGResourceUsage> outputs,
                  const RGResolvedResources& resources,
                  std::uint32_t& rejectedAccessCount) noexcept
        : m_passName(passName)
        , m_executionIndex(executionIndex)
        , m_commands(&commands)
        , m_inputs(inputs)
        , m_outputs(outputs)
        , m_resources(&resources)
        , m_rejectedAccessCount(&rejectedAccessCount)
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

    /// Real texture behind @p id for this frame. Returns an invalid handle
    /// when the frame has none (for example the swapchain while headless).
    /// Asking for a resource the pass did not declare also returns an invalid
    /// handle, and is counted in the execution snapshot as a rejected access.
    [[nodiscard]] Graphics::TextureHandle Texture(RGResourceId id) noexcept
    {
        if (!Declares(id))
        {
            ++*m_rejectedAccessCount;
            return {};
        }
        return m_resources->Texture(id);
    }

private:
    [[nodiscard]] bool Declares(RGResourceId id) const noexcept
    {
        if (id == RGResourceId::kInvalid)
        {
            return false;
        }
        for (const auto& usage : m_inputs)
        {
            if (usage.resource == id)
            {
                return true;
            }
        }
        for (const auto& usage : m_outputs)
        {
            if (usage.resource == id)
            {
                return true;
            }
        }
        return false;
    }

    std::string_view                  m_passName;
    std::uint32_t                     m_executionIndex = 0;
    Graphics::GraphicsCommandList*    m_commands = nullptr;
    std::span<const RGResourceUsage>  m_inputs;
    std::span<const RGResourceUsage>  m_outputs;
    const RGResolvedResources*        m_resources = nullptr;
    std::uint32_t*                    m_rejectedAccessCount = nullptr;
};

} // namespace SagaEngine::Render::RG
