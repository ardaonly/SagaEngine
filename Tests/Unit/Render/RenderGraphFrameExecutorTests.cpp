// SPDX-License-Identifier: MPL-2.0
/// @file RenderGraphFrameExecutorTests.cpp
/// @brief Frame executor and pass context tests: one command list per frame,
///        recorded by passes and submitted once between Begin/EndFrame.

#include <gtest/gtest.h>

#include "RecordingGraphicsBackend.h"

#include "SagaEngine/Render/RenderGraph/RenderGraphFrameExecutor.h"
#include "SagaEngine/Render/RenderGraph/RenderGraph.h"
#include "SagaEngine/Graphics/Backend/GraphicsBackend.h"

#include <string>
#include <variant>
#include <vector>

namespace
{

namespace RG = SagaEngine::Render::RG;

namespace Graphics = SagaEngine::Graphics;

using SagaTests::Render::RecordingGraphicsBackend;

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

Graphics::GraphicsRenderPassDesc ClearColorPass(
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
    const auto swapchain = graph.ImportSwapchain();
    Graphics::TextureHandle seenColor{};
    Graphics::TextureHandle seenSwapchain{};

    graph.AddPass("scene",
                  {},
                  {Write(color)},
                  [&seenColor, color](RG::RGPassContext& context)
                  {
                      seenColor = context.Texture(color);
                      auto& commands = context.Commands();
                      ASSERT_TRUE(commands.BeginRenderPass(
                          ClearColorPass(seenColor)));
                      ASSERT_TRUE(commands.SetPipeline(FakePipeline()));
                      ASSERT_TRUE(commands.Draw({3u}));
                      ASSERT_TRUE(commands.EndRenderPass());
                  });
    graph.AddPass("present",
                  {Read(color)},
                  {Write(swapchain)},
                  [&seenSwapchain, swapchain](RG::RGPassContext& context)
                  {
                      seenSwapchain = context.Texture(swapchain);
                      auto& commands = context.Commands();
                      Graphics::GraphicsRenderPassDesc load{};
                      load.colorCount = 1u;
                      load.colors[0].target = seenSwapchain;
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
    EXPECT_EQ(result.rejectedResourceAccessCount, 0u);
    EXPECT_TRUE(seenColor.IsValid());
    EXPECT_FALSE(Graphics::IsSwapchainTexture(seenColor));
    EXPECT_TRUE(Graphics::IsSwapchainTexture(seenSwapchain));
    EXPECT_EQ(backend.submitCalls, 1u);
    // Four commands per pass, plus a timing scope around each pass.
    EXPECT_EQ(backend.submittedCommandCount, 12u);
    EXPECT_EQ(backend.submittedDrawCount, 2u);
    EXPECT_EQ(executor.LastCommands().RenderPasses().size(), 2u);
    EXPECT_TRUE(executor.LastCommands().IsClosed());
}

TEST(RenderGraphValidation, EveryNamedPassIsAGpuTimingScope)
{
    RG::RenderGraph graph;
    RG::RenderGraphFrameExecutor executor;
    RecordingGraphicsBackend backend;
    const auto color = graph.AddTexture(TextureDesc());
    const auto swapchain = graph.ImportSwapchain();
    const auto drawInto = [](RG::RGResourceId target) {
        return [target](RG::RGPassContext& context) {
            auto& commands = context.Commands();
            ASSERT_TRUE(commands.BeginRenderPass(ClearColorPass(context.Texture(target))));
            ASSERT_TRUE(commands.SetPipeline(FakePipeline()));
            ASSERT_TRUE(commands.Draw({3u}));
            ASSERT_TRUE(commands.EndRenderPass());
        };
    };
    graph.AddPass("Scene", {}, {Write(color)}, drawInto(color));
    graph.AddPass("ToneMap", {Read(color)}, {Write(swapchain)}, drawInto(swapchain));

    ASSERT_TRUE(graph.Compile());
    const auto result = executor.Execute(graph, backend);
    ASSERT_TRUE(result.submitted);

    const auto& commands = executor.LastCommands();
    std::vector<std::string> opened;
    int depth = 0;
    for (const auto& command : commands.Commands())
    {
        if (const auto* begin = std::get_if<Graphics::BeginTimingScopeCommand>(&command))
        {
            EXPECT_EQ(depth, 0);
            ++depth;
            opened.emplace_back(commands.TimingScopeName(*begin));
        }
        else if (std::holds_alternative<Graphics::EndTimingScopeCommand>(command))
        {
            EXPECT_EQ(depth, 1);
            --depth;
        }
    }
    EXPECT_EQ(depth, 0);
    EXPECT_EQ(opened, (std::vector<std::string>{"Scene", "ToneMap"}));
    EXPECT_EQ(commands.Diagnostics().timingScopeCount, 2u);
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
                  [color](RG::RGPassContext& context)
                  {
                      ASSERT_TRUE(context.Commands().BeginRenderPass(
                          ClearColorPass(context.Texture(color))));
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

TEST(RenderGraphValidation, FrameExecutorCanRecordIntoAFrameTheCallerOpened)
{
    RG::RenderGraph graph;
    RG::RenderGraphFrameExecutor executor;
    RecordingGraphicsBackend backend;
    const auto color = graph.AddTexture(TextureDesc());
    graph.AddPass("write",
                  {},
                  {Write(color)},
                  [&backend](RG::RGPassContext&)
                  { backend.events.push_back("pass"); });
    ASSERT_TRUE(graph.Compile());

    RG::RGFrameExecutionDesc desc;
    desc.frameAlreadyOpen = true;
    const auto result = executor.Execute(graph, backend, desc);

    EXPECT_TRUE(result.submitted);
    EXPECT_EQ(backend.beginFrameCalls, 0u);
    EXPECT_EQ(backend.endFrameCalls, 0u);
    EXPECT_EQ(backend.submitCalls, 1u);
    EXPECT_EQ(backend.events,
              (std::vector<std::string>{"pass", "submit"}));
}
