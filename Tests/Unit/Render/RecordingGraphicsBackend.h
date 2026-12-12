// SPDX-License-Identifier: MPL-2.0
/// @file RecordingGraphicsBackend.h
/// @brief Test-only graphics backend that records what the render graph asks
///        of it: frame brackets, submits and texture create/destroy calls.

#pragma once

#include "SagaEngine/Graphics/Backend/GraphicsBackend.h"

#include <cstdint>
#include <string>
#include <vector>

namespace SagaTests::Render
{

namespace Graphics = ::SagaEngine::Graphics;

// Textures get real-looking handles so the frame executor can pool them;
// every other resource call is inert.
class RecordingGraphicsBackend final : public Graphics::IGraphicsBackend
{
public:
    bool Initialize(const Graphics::RenderBackendDesc&,
                    const Graphics::SwapchainDesc&) override
    {
        return true;
    }
    void Shutdown() override {}
    void Resize(std::uint32_t width, std::uint32_t height) override
    {
        swapchainExtent = {width, height};
    }

    Graphics::TextureHandle CreateTexture(
        const Graphics::TextureDesc& desc) override
    {
        if (failCreateTexture)
        {
            return {};
        }
        createdTextures.push_back(desc);
        Graphics::TextureHandle handle{};
        handle.index = static_cast<std::uint32_t>(createdTextures.size());
        handle.generation = 1u;
        return handle;
    }
    Graphics::TextureHandle CreateTexture(const Graphics::TextureDesc& desc,
                                          Graphics::GraphicsDataView) override
    {
        return CreateTexture(desc);
    }
    Graphics::BufferHandle CreateBuffer(const Graphics::BufferDesc&) override
    {
        return {};
    }
    Graphics::BufferHandle CreateBuffer(const Graphics::BufferDesc&,
                                        Graphics::GraphicsDataView) override
    {
        return {};
    }
    Graphics::ShaderHandle CreateShader(const Graphics::ShaderDesc&) override
    {
        return {};
    }
    Graphics::PipelineHandle CreatePipeline(const Graphics::PipelineDesc&) override
    {
        return {};
    }
    Graphics::SamplerHandle CreateSampler(const Graphics::SamplerDesc&) override
    {
        return {};
    }

    void DestroyTexture(Graphics::TextureHandle handle) override
    {
        destroyedTextures.push_back(handle);
    }
    void DestroyBuffer(Graphics::BufferHandle) override {}
    void DestroyShader(Graphics::ShaderHandle) override {}
    void DestroyPipeline(Graphics::PipelineHandle) override {}
    void DestroySampler(Graphics::SamplerHandle) override {}

    void BeginFrame() override
    {
        ++beginFrameCalls;
        events.push_back("begin");
    }

    void EndFrame() override
    {
        ++endFrameCalls;
        events.push_back("end");
    }

    Graphics::TextureHandle GetSwapchainTexture() const noexcept override
    {
        return hasSwapchain ? Graphics::SwapchainTextureHandle()
                            : Graphics::TextureHandle{};
    }

    Graphics::GraphicsExtent GetSwapchainExtent() const noexcept override
    {
        return hasSwapchain ? swapchainExtent : Graphics::GraphicsExtent{};
    }

    bool Submit(const Graphics::GraphicsCommandList& commands) override
    {
        events.push_back("submit");
        ++submitCalls;
        submittedCommandCount = commands.Commands().size();
        submittedDrawCount = commands.Diagnostics().drawCount;
        lastSubmitFailure = failSubmit
                                ? Graphics::GraphicsSubmitFailure::UnknownResource
                                : Graphics::GraphicsSubmitFailure::None;
        return !failSubmit;
    }

    Graphics::GraphicsSubmitFailure GetLastSubmitFailure()
        const noexcept override
    {
        return lastSubmitFailure;
    }

    Graphics::RenderBackendStatus GetStatus() const noexcept override
    {
        return {};
    }
    Graphics::RenderBackendCapabilities GetCapabilities() const noexcept override
    {
        return {};
    }
    Graphics::GraphicsResourceMemoryReport GetResourceMemoryReport()
        const noexcept override
    {
        return {};
    }
    Graphics::GraphicsResourceFailure GetLastResourceFailure()
        const noexcept override
    {
        return {};
    }
    Graphics::GraphicsResourceLeakSummary GetLastShutdownResourceLeakSummary()
        const noexcept override
    {
        return {};
    }
    Graphics::GraphicsResourceQueryResult QueryResource(
        Graphics::GraphicsResourceKind,
        Graphics::GraphicsHandle) const override
    {
        return {};
    }

    std::uint32_t beginFrameCalls = 0;
    std::uint32_t endFrameCalls = 0;
    std::uint32_t submitCalls = 0;
    std::size_t submittedCommandCount = 0;
    std::uint32_t submittedDrawCount = 0;
    bool failSubmit = false;
    bool failCreateTexture = false;
    bool hasSwapchain = true;
    Graphics::GraphicsExtent swapchainExtent{64u, 32u};
    Graphics::GraphicsSubmitFailure lastSubmitFailure =
        Graphics::GraphicsSubmitFailure::None;
    std::vector<Graphics::TextureDesc> createdTextures;
    std::vector<Graphics::TextureHandle> destroyedTextures;
    std::vector<std::string> events;
};

} // namespace SagaTests::Render
