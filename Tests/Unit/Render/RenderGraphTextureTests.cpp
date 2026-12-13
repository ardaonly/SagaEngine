// SPDX-License-Identifier: MPL-2.0
/// @file RenderGraphTextureTests.cpp
/// @brief Graph textures on real handles: the imported swapchain, sizing
///        rules, which textures a pass may reach, and the executor's pool.

#include <gtest/gtest.h>

#include "RecordingGraphicsBackend.h"

#include "SagaEngine/Graphics/Backend/GraphicsBackend.h"
#include "SagaEngine/Render/RenderGraph/RenderGraph.h"
#include "SagaEngine/Render/RenderGraph/RenderGraphFrameExecutor.h"

#include <algorithm>
#include <string>
#include <vector>

namespace
{

namespace RG = SagaEngine::Render::RG;
namespace Graphics = SagaEngine::Graphics;
using SagaTests::Render::RecordingGraphicsBackend;

RG::RGTextureDesc Fixed(const char* name,
                        std::uint32_t width = 8u,
                        std::uint32_t height = 8u)
{
    RG::RGTextureDesc desc;
    desc.debugName = name;
    desc.width = width;
    desc.height = height;
    return desc;
}

RG::RGTextureDesc ScreenSized(const char* name)
{
    RG::RGTextureDesc desc;
    desc.debugName = name;
    desc.sizing = RG::RGTextureSizing::MatchSwapchain;
    return desc;
}

RG::RGTextureDesc Depth(const char* name)
{
    auto desc = ScreenSized(name);
    desc.format = Graphics::ResourceFormat::Depth32Float;
    desc.usage = Graphics::TextureUsageFlags::DepthStencil;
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

bool HasDiagnostic(const RG::RenderGraph& graph,
                   RG::RGDiagnosticCode code,
                   RG::RGResourceId resource)
{
    const auto& diagnostics = graph.GetLastCompileSnapshot().diagnostics;
    return std::any_of(diagnostics.begin(),
                       diagnostics.end(),
                       [&](const RG::RGDiagnostic& diagnostic)
                       {
                           return diagnostic.code == code &&
                                  diagnostic.resource == resource;
                       });
}

// Offscreen color, then a pass that reads it and writes the swapchain.
struct TwoPassGraph
{
    RG::RenderGraph graph;
    RG::RGResourceId color = RG::RGResourceId::kInvalid;
    RG::RGResourceId swapchain = RG::RGResourceId::kInvalid;

    explicit TwoPassGraph(const RG::RGTextureDesc& colorDesc)
    {
        color = graph.AddTexture(colorDesc);
        swapchain = graph.ImportSwapchain();
        graph.AddPass("scene", {}, {Write(color)}, [](RG::RGPassContext&) {});
        graph.AddPass("present",
                      {Read(color)},
                      {Write(swapchain)},
                      [](RG::RGPassContext&) {});
        EXPECT_TRUE(graph.Compile());
    }
};

} // namespace

TEST(RenderGraphTextures, ImportedSwapchainCanBeReadWithoutAProducer)
{
    RG::RenderGraph graph;
    const auto swapchain = graph.ImportSwapchain();
    EXPECT_EQ(graph.ImportSwapchain(), swapchain);
    graph.AddPass("overlay", {Read(swapchain)}, {}, [](RG::RGPassContext&) {});

    EXPECT_TRUE(graph.Compile());
    EXPECT_EQ(graph.ResourceCount(), 1u);
    EXPECT_NE(graph.DumpLastCompile().find(
                  "1 texture \"Swapchain\" imported=swapchain"),
              std::string::npos);
}

TEST(RenderGraphTextures, OwnTextureStillNeedsAProducer)
{
    RG::RenderGraph graph;
    const auto color = graph.AddTexture(Fixed("color"));
    graph.AddPass("read", {Read(color)}, {}, [](RG::RGPassContext&) {});

    EXPECT_FALSE(graph.Compile());
    EXPECT_TRUE(HasDiagnostic(
        graph, RG::RGDiagnosticCode::MissingOutputProducer, color));
}

TEST(RenderGraphTextures, SizingMustMatchTheSizeFields)
{
    RG::RenderGraph graph;
    auto screenWithSize = ScreenSized("screen with size");
    screenWithSize.width = 16u;
    const auto badScreen = graph.AddTexture(screenWithSize);
    const auto badFixed = graph.AddTexture(Fixed("fixed without size", 0u, 4u));
    const auto goodScreen = graph.AddTexture(ScreenSized("screen"));

    EXPECT_FALSE(graph.Compile());
    EXPECT_TRUE(HasDiagnostic(
        graph, RG::RGDiagnosticCode::InvalidTextureDesc, badScreen));
    EXPECT_TRUE(HasDiagnostic(
        graph, RG::RGDiagnosticCode::InvalidTextureDesc, badFixed));
    EXPECT_FALSE(HasDiagnostic(
        graph, RG::RGDiagnosticCode::InvalidTextureDesc, goodScreen));
    EXPECT_NE(graph.DumpLastCompile().find("sizing=swapchain"),
              std::string::npos);
}

TEST(RenderGraphTextures, TextureUsageMustFitItsFormat)
{
    RG::RenderGraph graph;
    auto depthAsColor = Fixed("depth format as color");
    depthAsColor.format = Graphics::ResourceFormat::Depth24Stencil8;
    auto sampledOnly = Fixed("not a target");
    sampledOnly.usage = Graphics::TextureUsageFlags::Sampled;
    const auto first = graph.AddTexture(depthAsColor);
    const auto second = graph.AddTexture(sampledOnly);
    const auto depth = graph.AddTexture(Depth("depth"));

    EXPECT_FALSE(graph.Compile());
    EXPECT_TRUE(HasDiagnostic(
        graph, RG::RGDiagnosticCode::InvalidTextureDesc, first));
    EXPECT_TRUE(HasDiagnostic(
        graph, RG::RGDiagnosticCode::InvalidTextureDesc, second));
    EXPECT_FALSE(HasDiagnostic(
        graph, RG::RGDiagnosticCode::InvalidTextureDesc, depth));
}

TEST(RenderGraphTextures, PassReachesOnlyTheTexturesItDeclared)
{
    RG::RenderGraph graph;
    RG::RGResolvedResources resources;
    const auto color = graph.AddTexture(Fixed("color"));
    const auto other = graph.AddTexture(Fixed("other"));
    Graphics::TextureHandle real{};
    real.index = 5u;
    real.generation = 1u;
    resources.SetTexture(color, real);
    resources.SetTexture(other, real);

    Graphics::TextureHandle declared{};
    Graphics::TextureHandle undeclared{};
    graph.AddPass("write other", {}, {Write(other)}, [](RG::RGPassContext&) {});
    graph.AddPass("write color",
                  {},
                  {Write(color)},
                  [&](RG::RGPassContext& context)
                  {
                      declared = context.Texture(color);
                      undeclared = context.Texture(other);
                      EXPECT_FALSE(
                          context.Texture(RG::RGResourceId::kInvalid).IsValid());
                  });

    ASSERT_TRUE(graph.Compile());
    Graphics::GraphicsCommandList commands;
    graph.Execute(commands, resources);

    EXPECT_EQ(declared.index, real.index);
    EXPECT_FALSE(undeclared.IsValid());
    EXPECT_EQ(graph.GetLastExecutionSnapshot().rejectedResourceAccessCount, 2u);
}

TEST(RenderGraphTextures, ExecutorCreatesSampledColorAndScreenSizedDepth)
{
    RG::RenderGraph graph;
    RG::RenderGraphFrameExecutor executor;
    RecordingGraphicsBackend backend;
    const auto color = graph.AddTexture(ScreenSized("color"));
    const auto depth = graph.AddTexture(Depth("depth"));
    const auto swapchain = graph.ImportSwapchain();
    const auto unused = graph.AddTexture(Fixed("unused"));
    (void)unused;
    graph.AddPass("scene", {}, {Write(color), Write(depth)},
                  [](RG::RGPassContext&) {});
    graph.AddPass("present", {Read(color), Read(depth)}, {Write(swapchain)},
                  [](RG::RGPassContext&) {});

    ASSERT_TRUE(graph.Compile());
    const auto result = executor.Execute(graph, backend);

    ASSERT_TRUE(result.submitted);
    ASSERT_EQ(backend.createdTextures.size(), 2u);
    const auto& colorDesc = backend.createdTextures[0];
    EXPECT_EQ(colorDesc.width, 64u);
    EXPECT_EQ(colorDesc.height, 32u);
    EXPECT_EQ(colorDesc.usage,
              Graphics::TextureUsageFlags::RenderTarget |
                  Graphics::TextureUsageFlags::Sampled);
    EXPECT_TRUE(Graphics::IsValidTextureUsage(colorDesc));
    const auto& depthDesc = backend.createdTextures[1];
    EXPECT_EQ(depthDesc.usage, Graphics::TextureUsageFlags::DepthStencil);
    EXPECT_TRUE(Graphics::IsValidTextureUsage(depthDesc));
    EXPECT_EQ(executor.PooledTextureCount(), 2u);
}

TEST(RenderGraphTextures, ExecutorReusesTexturesAcrossFrames)
{
    TwoPassGraph frame(Fixed("color"));
    RG::RenderGraphFrameExecutor executor;
    RecordingGraphicsBackend backend;

    for (int i = 0; i < 4; ++i)
    {
        ASSERT_TRUE(executor.Execute(frame.graph, backend).submitted);
    }

    EXPECT_EQ(backend.createdTextures.size(), 1u);
    EXPECT_TRUE(backend.destroyedTextures.empty());
}

TEST(RenderGraphTextures, PersistentTextureIsReusedOnlyUnderItsOwnName)
{
    RG::RenderGraphFrameExecutor executor;
    RecordingGraphicsBackend backend;
    auto history = Fixed("history");
    history.lifetime = RG::RGLifetime::Persistent;
    TwoPassGraph first(history);
    ASSERT_TRUE(executor.Execute(first.graph, backend).submitted);

    auto renamed = history;
    renamed.debugName = "other history";
    TwoPassGraph second(renamed);
    ASSERT_TRUE(executor.Execute(second.graph, backend).submitted);
    EXPECT_EQ(backend.createdTextures.size(), 2u);

    // A transient texture of the same shape does not take a persistent one.
    TwoPassGraph third(Fixed("history"));
    ASSERT_TRUE(executor.Execute(third.graph, backend).submitted);
    EXPECT_EQ(backend.createdTextures.size(), 3u);
}

TEST(RenderGraphTextures, IdleTexturesAreDestroyedAfterThreeFrames)
{
    RG::RenderGraphFrameExecutor executor;
    RecordingGraphicsBackend backend;
    TwoPassGraph withColor(Fixed("color"));
    RG::RenderGraph empty;
    empty.AddPass("idle", [](RG::RGPassContext&) {});
    ASSERT_TRUE(empty.Compile());

    ASSERT_TRUE(executor.Execute(withColor.graph, backend).submitted);
    ASSERT_TRUE(executor.Execute(empty, backend).submitted);
    ASSERT_TRUE(executor.Execute(empty, backend).submitted);
    EXPECT_EQ(executor.PooledTextureCount(), 1u);
    EXPECT_TRUE(backend.destroyedTextures.empty());

    ASSERT_TRUE(executor.Execute(empty, backend).submitted);
    EXPECT_EQ(executor.PooledTextureCount(), 0u);
    EXPECT_EQ(backend.destroyedTextures.size(), 1u);
}

TEST(RenderGraphTextures, ResizeDropsScreenSizedTexturesAtOnce)
{
    RG::RenderGraphFrameExecutor executor;
    RecordingGraphicsBackend backend;
    RG::RenderGraph graph;
    const auto screen = graph.AddTexture(ScreenSized("screen"));
    const auto fixed = graph.AddTexture(Fixed("fixed"));
    graph.AddPass("draw", {}, {Write(screen), Write(fixed)},
                  [](RG::RGPassContext&) {});
    ASSERT_TRUE(graph.Compile());
    ASSERT_TRUE(executor.Execute(graph, backend).submitted);
    ASSERT_EQ(backend.createdTextures.size(), 2u);

    backend.Resize(128u, 96u);
    ASSERT_TRUE(executor.Execute(graph, backend).submitted);

    ASSERT_EQ(backend.destroyedTextures.size(), 1u);
    EXPECT_EQ(backend.destroyedTextures[0].index, 1u);
    ASSERT_EQ(backend.createdTextures.size(), 3u);
    EXPECT_EQ(backend.createdTextures[2].width, 128u);
    EXPECT_EQ(backend.createdTextures[2].height, 96u);
    EXPECT_EQ(executor.PooledTextureCount(), 2u);
}

TEST(RenderGraphTextures, FailedTextureSkipsTheFrameBeforeItOpens)
{
    TwoPassGraph frame(Fixed("color"));
    RG::RenderGraphFrameExecutor executor;
    RecordingGraphicsBackend backend;
    backend.failCreateTexture = true;

    const auto result = executor.Execute(frame.graph, backend);

    EXPECT_FALSE(result.submitted);
    EXPECT_EQ(result.skipReason,
              RG::RGFrameExecutionSkipReason::TextureCreateFailed);
    EXPECT_EQ(result.failedTexture, frame.color);
    EXPECT_EQ(backend.beginFrameCalls, 0u);
    EXPECT_TRUE(backend.events.empty());
}

TEST(RenderGraphTextures, ScreenSizedTextureNeedsASwapchain)
{
    TwoPassGraph frame(ScreenSized("color"));
    RG::RenderGraphFrameExecutor executor;
    RecordingGraphicsBackend backend;
    backend.hasSwapchain = false;

    const auto result = executor.Execute(frame.graph, backend);

    EXPECT_EQ(result.skipReason,
              RG::RGFrameExecutionSkipReason::TextureCreateFailed);
    EXPECT_EQ(result.failedTexture, frame.color);
    EXPECT_TRUE(backend.createdTextures.empty());
}

TEST(RenderGraphTextures, ReleaseDestroysEveryPooledTexture)
{
    TwoPassGraph frame(Fixed("color"));
    RG::RenderGraphFrameExecutor executor;
    RecordingGraphicsBackend backend;
    ASSERT_TRUE(executor.Execute(frame.graph, backend).submitted);

    executor.ReleasePooledTextures(backend);

    EXPECT_EQ(executor.PooledTextureCount(), 0u);
    EXPECT_EQ(backend.destroyedTextures.size(), 1u);
}

namespace
{

Graphics::TextureHandle OwnedHandle(std::uint32_t index)
{
    Graphics::TextureHandle handle{};
    handle.index = index;
    handle.generation = 3u;
    return handle;
}

} // namespace

TEST(RenderGraphTextures, ImportedTextureCanBeReadWithoutAProducer)
{
    RG::RenderGraph graph;
    const auto scene = graph.ImportTexture("hdr scene", OwnedHandle(42u));
    ASSERT_NE(scene, RG::RGResourceId::kInvalid);
    EXPECT_EQ(graph.ImportTexture("hdr scene again", OwnedHandle(42u)), scene);
    graph.AddPass("tone map", {Read(scene)}, {}, [](RG::RGPassContext&) {});

    EXPECT_TRUE(graph.Compile());
    EXPECT_EQ(graph.ResourceCount(), 1u);
    EXPECT_NE(graph.DumpLastCompile().find(
                  "texture \"hdr scene\" imported=texture"),
              std::string::npos);
}

TEST(RenderGraphTextures, ImportTextureRejectsInvalidAndRoutesTheSwapchain)
{
    RG::RenderGraph graph;
    EXPECT_EQ(graph.ImportTexture("nothing", Graphics::TextureHandle{}),
              RG::RGResourceId::kInvalid);
    const auto swapchain =
        graph.ImportTexture("back buffer", Graphics::SwapchainTextureHandle());
    EXPECT_EQ(swapchain, graph.ImportSwapchain());
    EXPECT_EQ(graph.ResourceCount(), 1u);

    auto otherGeneration = OwnedHandle(42u);
    const auto first = graph.ImportTexture("a", OwnedHandle(42u));
    otherGeneration.generation = 4u;
    EXPECT_NE(graph.ImportTexture("b", otherGeneration), first);
}

TEST(RenderGraphTextures, ExecutorHandsImportedTextureToPassesWithoutPooling)
{
    RG::RenderGraph graph;
    RG::RenderGraphFrameExecutor executor;
    RecordingGraphicsBackend backend;
    const auto scene = graph.ImportTexture("hdr scene", OwnedHandle(42u));
    const auto swapchain = graph.ImportSwapchain();
    Graphics::TextureHandle seen{};
    graph.AddPass("tone map",
                  {Read(scene)},
                  {Write(swapchain)},
                  [&](RG::RGPassContext& context)
                  { seen = context.Texture(scene); });

    ASSERT_TRUE(graph.Compile());
    for (int i = 0; i < 5; ++i)
    {
        ASSERT_TRUE(executor.Execute(graph, backend).submitted);
    }

    EXPECT_EQ(seen.index, 42u);
    EXPECT_EQ(seen.generation, 3u);
    EXPECT_TRUE(backend.createdTextures.empty());
    EXPECT_EQ(executor.PooledTextureCount(), 0u);
    executor.ReleasePooledTextures(backend);
    EXPECT_TRUE(backend.destroyedTextures.empty());
}
