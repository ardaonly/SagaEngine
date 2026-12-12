// SPDX-License-Identifier: MPL-2.0
/// @file RGPassContext.h
/// @brief What a render-graph pass receives while it executes.

#pragma once

#include <cstdint>
#include <string_view>

namespace SagaEngine::Render::RG
{

/// Execution context handed to one pass callback.
///
/// The context is owned by RenderGraph and lives only for the duration of
/// the callback, so passes must not store it. It deliberately exposes no
/// backend object: passes reach GPU work through SagaGraphics vocabulary
/// that is added here, never through a native device, context or the whole
/// graphics backend.
class RGPassContext
{
public:
    RGPassContext(std::string_view passName,
                  std::uint32_t executionIndex) noexcept
        : m_passName(passName)
        , m_executionIndex(executionIndex)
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

private:
    std::string_view m_passName;
    std::uint32_t    m_executionIndex = 0;
};

} // namespace SagaEngine::Render::RG
