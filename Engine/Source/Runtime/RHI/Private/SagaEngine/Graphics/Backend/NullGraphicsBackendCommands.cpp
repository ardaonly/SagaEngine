// SPDX-License-Identifier: MPL-2.0
/// @file NullGraphicsBackendCommands.cpp
/// @brief Command-list submission for the null graphics backend.
///
/// The null backend issues no work. Submit runs the same resource checks a
/// native backend runs before resolving, then counts the list and its draws so
/// tests can see what a frame would have drawn.

#include "SagaEngine/Graphics/Backend/GraphicsBackend.h"

namespace SagaEngine::Graphics
{

TextureHandle NullGraphicsBackend::GetSwapchainTexture() const noexcept
{
    const RenderBackendStatus status = GetStatus();
    return status.initialized &&
                   status.health != RenderBackendHealth::Headless
               ? SwapchainTextureHandle()
               : TextureHandle{};
}

GraphicsExtent NullGraphicsBackend::GetSwapchainExtent() const noexcept
{
    return GetSwapchainTexture().IsValid() ? GraphicsExtent{Width(), Height()}
                                           : GraphicsExtent{};
}

bool NullGraphicsBackend::Submit(const GraphicsCommandList& commands)
{
    if (!GetStatus().initialized)
    {
        m_LastSubmitFailure = GraphicsSubmitFailure::BackendNotInitialized;
        return false;
    }

    m_LastSubmitFailure = ValidateCommandListResources(commands, *this);
    if (m_LastSubmitFailure != GraphicsSubmitFailure::None)
    {
        return false;
    }

    ++m_SubmittedListCount;
    m_SubmittedDrawCount += commands.Diagnostics().drawCount;
    return true;
}

GraphicsSubmitFailure NullGraphicsBackend::GetLastSubmitFailure()
    const noexcept
{
    return m_LastSubmitFailure;
}

std::uint64_t NullGraphicsBackend::GetSubmittedListCountForTesting()
    const noexcept
{
    return m_SubmittedListCount;
}

std::uint64_t NullGraphicsBackend::GetSubmittedDrawCountForTesting()
    const noexcept
{
    return m_SubmittedDrawCount;
}

} // namespace SagaEngine::Graphics
