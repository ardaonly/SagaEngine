// SPDX-License-Identifier: MPL-2.0
/// @file RenderGraphFrameExecutorTests.cpp
/// @brief Frame executor and pass context tests: one command list per frame,
///        recorded by passes and submitted once between Begin/EndFrame.

#include <gtest/gtest.h>

#include "SagaEngine/Render/RenderGraph/RenderGraphFrameExecutor.h"
#include "SagaEngine/Render/RenderGraph/RenderGraph.h"
#include "SagaEngine/Graphics/Backend/GraphicsBackend.h"

#include <string>
#include <vector>

namespace
{

namespace RG = SagaEngine::Render::RG;

namespace Graphics = SagaEngine::Graphics;

// Records frame lifecycle and submit calls; every resource call is inert
// because the frame executor only brackets graph execution with
// Begin/EndFrame and submits the frame's command list once.
class RecordingGraphicsBackend final : public Graphics::IGraphicsBackend
{
public:
    bool Initialize(const Graphics::RenderBackendDesc&,
                    const Graphics::SwapchainDesc&) override
    {
        return true;
    }
    void Shutdown() override {}
    void Resize(std::uint32_t, std::uint32_t) override {}

    Graphics::TextureHandle CreateTexture(const Graphics::TextureDesc&) override
    {
        return {};
    }
    Graphics::TextureHandle CreateTexture(const Graphics::TextureDesc&,
                                          Graphics::GraphicsDataView) override
    {
        return {};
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

    void DestroyTexture(Graphics::TextureHandle) override {}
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
        return Graphics::SwapchainTextureHandle();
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
    Graphics::GraphicsSubmitFailure lastSubmitFailure =
        Graphics::GraphicsSubmitFailure::None;
    std::vector<std::string> events;
};

// Runs the graph into a throwaway list for tests that only check ordering.
void ExecuteGraph(RG::RenderGraph& graph)
{
    Graphics::GraphicsCommandList commands;
    graph.Execute(commands);
}

Graphics::PipelineHandle FakePipeline()
{
    Graphics::PipelineHandle handle{};
    handle.index = 7u;
    handle.generation = 1u;
    return handle;
}

Graphics::GraphicsRenderPassDesc ClearSwapchainPass(
    Graphics::TextureHandle target)
{
    Graphics::GraphicsRenderPassDesc desc{};
    desc.colorCount = 1u;
    desc.colors[0].target = target;
    desc.colors[0].load = Graphics::GraphicsLoadOp::Clear;
    desc.colors[0].clearColor = {0.1f, 0.2f, 0.3f, 1.0f};
    return desc;
}

RG::RGTextureDesc TextureDesc(const char* name = "color")
{
    RG::RGTextureDesc desc;
    desc.debugName = name;
    desc.width = 4;
    desc.height = 4;
    return desc;
}

RG::RGResourceUsage Read(RG::RGResourceId id)
{
    return {id, RG::RGAccess::Read};
}

RG::RGResourceUsage Write(RG::RGResourceId id)
{
    return {id, RG::RGAccess::Write};
}

} // namespace

TEST(RenderGraphValidation, FrameExecutorWrapsGraphExecutionInFrameLifecycle)
{
    RG::RenderGraph graph;
    RG::RenderGraphFrameExecutor executor;
    RecordingGraphicsBackend backend;
    const auto color = graph.AddTexture(TextureDesc());

    graph.AddPass("write",
                  {},
                  {Write(color)},
                  [&backend](RG::RGPassContext&)
                  {
                      backend.events.push_back("pass");
                  });

    ASSERT_TRUE(graph.Compile());
    const auto result = executor.Execute(graph, backend);

    EXPECT_TRUE(result.attempted);
    EXPECT_TRUE(result.submitted);
    EXPECT_EQ(result.skipReason, RG::RGFrameExecutionSkipReason::None);
    EXPECT_EQ(result.executedPassCount, 1u);
    EXPECT_EQ(backend.beginFrameCalls, 1u);
    EXPECT_EQ(backend.endFrameCalls, 1u);
    EXPECT_EQ(backend.events,
              (std::vector<std::string>{"begin", "pass", "submit", "end"}));
    EXPECT_EQ(backend.submitCalls, 1u);
    EXPECT_TRUE(graph.GetLastExecutionSnapshot().executed);
}

TEST(RenderGraphValidation, FrameExecutorSkipsInvalidCompileWithoutSubmitting)
{
    RG::RenderGraph graph;
    RG::RenderGraphFrameExecutor executor;
    RecordingGraphicsBackend backend;
    int executeCount = 0;

    graph.AddPass("invalid",
                  {Read(RG::RGResourceId::kInvalid)},
                  {},
                  [&executeCount](RG::RGPassContext&)
                  {
                      ++executeCount;
                  });

    ASSERT_FALSE(graph.Compile());
    const auto result = executor.Execute(graph, backend);

    EXPECT_TRUE(result.attempted);
    EXPECT_FALSE(result.submitted);
    EXPECT_EQ(result.skipReason, RG::RGFrameExecutionSkipReason::InvalidCompile);
    EXPECT_EQ(result.executedPassCount, 0u);
    EXPECT_EQ(executeCount, 0);
    EXPECT_EQ(backend.beginFrameCalls, 0u);
    EXPECT_EQ(backend.endFrameCalls, 0u);
    EXPECT_TRUE(backend.events.empty());
}

TEST(RenderGraphValidation, FrameExecutorSkipsDirtyGraphWithoutSubmitting)
{
    RG::RenderGraph graph;
    RG::RenderGraphFrameExecutor executor;
    RecordingGraphicsBackend backend;
    int executeCount = 0;

    graph.AddPass("first",
                  [&executeCount](RG::RGPassContext&)
                  {
                      ++executeCount;
                  });

    ASSERT_TRUE(graph.Compile());
    graph.AddPass("second",
                  [&executeCount](RG::RGPassContext&)
                  {
                      ++executeCount;
                  });

    const auto result = executor.Execute(graph, backend);

    EXPECT_TRUE(result.attempted);
    EXPECT_FALSE(result.submitted);
    EXPECT_EQ(
        result.skipReason,
        RG::RGFrameExecutionSkipReason::CompiledStateInvalidated);
    EXPECT_EQ(executeCount, 0);
    EXPECT_EQ(backend.beginFrameCalls, 0u);
    EXPECT_EQ(backend.endFrameCalls, 0u);
    EXPECT_TRUE(backend.events.empty());
}

TEST(RenderGraphValidation, FrameExecutorSkipsInvalidFrameWithoutSubmitting)
{
    RG::RenderGraph graph;
    RG::RenderGraphFrameExecutor executor;
    RecordingGraphicsBackend backend;
    int executeCount = 0;

    graph.AddPass("utility",
                  [&executeCount](RG::RGPassContext&)
                  {
                      ++executeCount;
                  });

    ASSERT_TRUE(graph.Compile());
    RG::RGFrameExecutionDesc desc{};
    desc.frameValid = false;
    const auto result = executor.Execute(graph, backend, desc);

    EXPECT_TRUE(result.attempted);
    EXPECT_FALSE(result.submitted);
    EXPECT_EQ(result.skipReason, RG::RGFrameExecutionSkipReason::InvalidFrame);
    EXPECT_EQ(executeCount, 0);
    EXPECT_EQ(backend.beginFrameCalls, 0u);
    EXPECT_EQ(backend.endFrameCalls, 0u);
    EXPECT_TRUE(backend.events.empty());
}

TEST(RenderGraphValidation, PassContextCarriesNameAndExecutionIndex)
{
    RG::RenderGraph graph;
    const auto color = graph.AddTexture(TextureDesc("color"));
    std::vector<std::string> seen;

    graph.AddPass("scene",
                  {},
                  {Write(color)},
                  [&seen](RG::RGPassContext& context)
                  {
                      seen.push_back(std::string(context.PassName()) + "#" +
                                     std::to_string(context.ExecutionIndex()));
                  });

    graph.AddPass("present",
                  {Read(color)},
                  {},
                  [&seen](RG::RGPassContext& context)
                  {
                      seen.push_back(std::string(context.PassName()) + "#" +
                                     std::to_string(context.ExecutionIndex()));
                  });
    ASSERT_TRUE(graph.Compile());
    ExecuteGraph(graph);

    EXPECT_EQ(seen, (std::vector<std::string>{"scene#0", "present#1"}));
}

TEST(RenderGraphValidation, PassesRecordIntoOneFrameListThatIsSubmittedOnce)
{
    RG::RenderGraph graph;
    RG::RenderGraphFrameExecutor executor;
    RecordingGraphicsBackend backend;
    const auto color = graph.AddTexture(TextureDesc());
    Graphics::TextureHandle seenSwapchain{};

    graph.AddPass("scene",
                  {},
                  {Write(color)},
                  [&seenSwapchain](RG::RGPassContext& context)
                  {
                      seenSwapchain = context.SwapchainTexture();
                      auto& commands = context.Commands();
                      ASSERT_TRUE(commands.BeginRenderPass(
                          ClearSwapchainPass(context.SwapchainTexture())));
                      ASSERT_TRUE(commands.SetPipeline(FakePipeline()));
                      ASSERT_TRUE(commands.Draw({3u}));
                      ASSERT_TRUE(commands.EndRenderPass());
                  });
    graph.AddPass("present",
                  {Read(color)},
                  {},
                  [](RG::RGPassContext& context)
                  {
                      auto& commands = context.Commands();
                      Graphics::GraphicsRenderPassDesc load{};
                      load.colorCount = 1u;
                      load.colors[0].target = context.SwapchainTexture();
                      ASSERT_TRUE(commands.BeginRenderPass(load));
                      ASSERT_TRUE(commands.SetPipeline(FakePipeline()));
                      ASSERT_TRUE(commands.Draw({6u}));
                      ASSERT_TRUE(commands.EndRenderPass());
                  });

    ASSERT_TRUE(graph.Compile());
    const auto result = executor.Execute(graph, backend);

    EXPECT_TRUE(result.submitted);
    EXPECT_EQ(result.skipReason, RG::RGFrameExecutionSkipReason::None);
    EXPECT_EQ(result.rejectedCommandCount, 0u);
    EXPECT_TRUE(Graphics::IsSwapchainTexture(seenSwapchain));
    EXPECT_EQ(backend.submitCalls, 1u);
    EXPECT_EQ(backend.submittedCommandCount, 8u);
    EXPECT_EQ(backend.submittedDrawCount, 2u);
    EXPECT_EQ(executor.LastCommands().RenderPasses().size(), 2u);
    EXPECT_TRUE(executor.LastCommands().IsClosed());
}

TEST(RenderGraphValidation, FrameIsNotSubmittedWhenAPassLeavesARenderPassOpen)
{
    RG::RenderGraph graph;
    RG::RenderGraphFrameExecutor executor;
    RecordingGraphicsBackend backend;
    const auto color = graph.AddTexture(TextureDesc());

    graph.AddPass("unfinished",
                  {},
                  {Write(color)},
                  [](RG::RGPassContext& context)
                  {
                      ASSERT_TRUE(context.Commands().BeginRenderPass(
                          ClearSwapchainPass(context.SwapchainTexture())));
                  });

    ASSERT_TRUE(graph.Compile());
    const auto result = executor.Execute(graph, backend);

    EXPECT_FALSE(result.submitted);
    EXPECT_EQ(result.skipReason,
              RG::RGFrameExecutionSkipReason::CommandListNotClosed);
    EXPECT_EQ(result.lastCommandError,
              Graphics::GraphicsCommandError::RenderPassStillOpen);
    EXPECT_EQ(backend.submitCalls, 0u);
    EXPECT_EQ(backend.events, (std::vector<std::string>{"begin", "end"}));
}

TEST(RenderGraphValidation, FrameReportsBackendSubmitFailure)
{
    RG::RenderGraph graph;
    RG::RenderGraphFrameExecutor executor;
    RecordingGraphicsBackend backend;
    backend.failSubmit = true;
    graph.AddPass("empty", [](RG::RGPassContext&) {});

    ASSERT_TRUE(graph.Compile());
    const auto result = executor.Execute(graph, backend);

    EXPECT_FALSE(result.submitted);
    EXPECT_EQ(result.skipReason, RG::RGFrameExecutionSkipReason::SubmitFailed);
    EXPECT_EQ(backend.endFrameCalls, 1u);
}

TEST(RenderGraphValidation, FrameCountsCommandsThePassesGotWrong)
{
    RG::RenderGraph graph;
    RG::RenderGraphFrameExecutor executor;
    RecordingGraphicsBackend backend;
    graph.AddPass("careless",
                  [](RG::RGPassContext& context)
                  {
                      EXPECT_FALSE(context.Commands().Draw({3u}));
                  });

    ASSERT_TRUE(graph.Compile());
    const auto first = executor.Execute(graph, backend);

    EXPECT_TRUE(first.submitted);
    EXPECT_EQ(first.rejectedCommandCount, 1u);
    EXPECT_EQ(first.lastCommandError,
              Graphics::GraphicsCommandError::RenderPassNotOpen);
    EXPECT_EQ(backend.submittedCommandCount, 0u);

    // The executor reuses its list, so the next frame starts clean.
    graph.Clear();
    graph.AddPass("quiet", [](RG::RGPassContext&) {});
    ASSERT_TRUE(graph.Compile());
    const auto second = executor.Execute(graph, backend);
    EXPECT_EQ(second.rejectedCommandCount, 0u);
}
