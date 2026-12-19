// SPDX-License-Identifier: MPL-2.0
/// @file GraphicsCommandListTests.cpp
/// @brief Recording rules of GraphicsCommandList and the null backend submit.

#include "SagaEngine/Graphics/Backend/GraphicsBackend.h"
#include "SagaEngine/Graphics/Commands/GraphicsCommandList.h"

#include <gtest/gtest.h>

#include <variant>

namespace
{

namespace Graphics = SagaEngine::Graphics;

template <typename HandleT>
HandleT FakeHandle(std::uint32_t index = 1u)
{
    HandleT handle{};
    handle.index = index;
    handle.generation = 1u;
    return handle;
}

Graphics::GraphicsRenderPassDesc ColorPass(Graphics::TextureHandle target)
{
    Graphics::GraphicsRenderPassDesc desc{};
    desc.colorCount = 1u;
    desc.colors[0].target = target;
    desc.colors[0].load = Graphics::GraphicsLoadOp::Clear;
    return desc;
}

Graphics::NullGraphicsBackend InitializedNullBackend(bool headless = false)
{
    Graphics::NullGraphicsBackend backend;
    Graphics::RenderBackendDesc desc{};
    desc.headless = headless;
    EXPECT_TRUE(backend.Initialize(desc, {}));
    return backend;
}

Graphics::PipelineHandle CreateNullPipeline(Graphics::NullGraphicsBackend& backend)
{
    Graphics::ShaderDesc vs{};
    vs.debugName = "vs";
    vs.stage = Graphics::ShaderStage::Vertex;
    vs.byteSize = 32u;
    Graphics::ShaderDesc fs = vs;
    fs.debugName = "fs";
    fs.stage = Graphics::ShaderStage::Fragment;

    Graphics::PipelineDesc desc{};
    desc.debugName = "pipeline";
    desc.vertexShader = backend.CreateShader(vs);
    desc.fragmentShader = backend.CreateShader(fs);
    return backend.CreatePipeline(desc);
}

} // namespace

TEST(GraphicsCommandList, RecordsAPassInOrder)
{
    Graphics::GraphicsCommandList list;
    const auto target = Graphics::SwapchainTextureHandle();

    ASSERT_TRUE(list.BeginRenderPass(ColorPass(target)));
    ASSERT_TRUE(list.SetPipeline(FakeHandle<Graphics::PipelineHandle>()));
    ASSERT_TRUE(list.SetBindingSet(FakeHandle<Graphics::BindingSetHandle>()));
    ASSERT_TRUE(list.SetVertexBuffer(FakeHandle<Graphics::BufferHandle>(1u)));
    ASSERT_TRUE(list.SetIndexBuffer(
        FakeHandle<Graphics::BufferHandle>(2u),
        Graphics::GraphicsIndexFormat::Uint16));
    ASSERT_TRUE(list.SetViewport({0.0f, 0.0f, 64.0f, 32.0f}));
    ASSERT_TRUE(list.SetScissor({0, 0, 64u, 32u}));
    ASSERT_TRUE(list.Draw({3u}));
    ASSERT_TRUE(list.DrawIndexed({6u}));
    ASSERT_TRUE(list.EndRenderPass());
    ASSERT_TRUE(list.Close());

    const auto commands = list.Commands();
    ASSERT_EQ(commands.size(), 10u);
    EXPECT_TRUE(std::holds_alternative<Graphics::BeginRenderPassCommand>(commands[0]));
    EXPECT_TRUE(std::holds_alternative<Graphics::SetPipelineCommand>(commands[1]));
    EXPECT_TRUE(std::holds_alternative<Graphics::DrawIndexedCommand>(commands[8]));
    EXPECT_TRUE(std::holds_alternative<Graphics::EndRenderPassCommand>(commands[9]));

    const auto& index = std::get<Graphics::SetIndexBufferCommand>(commands[4]);
    EXPECT_EQ(index.format, Graphics::GraphicsIndexFormat::Uint16);

    ASSERT_EQ(list.RenderPasses().size(), 1u);
    EXPECT_TRUE(Graphics::IsSwapchainTexture(list.RenderPasses()[0].colors[0].target));

    const auto diagnostics = list.Diagnostics();
    EXPECT_EQ(diagnostics.passCount, 1u);
    EXPECT_EQ(diagnostics.drawCount, 2u);
    EXPECT_EQ(diagnostics.indexedDrawCount, 1u);
    EXPECT_EQ(diagnostics.rejectedCommandCount, 0u);
}

TEST(GraphicsCommandList, RejectsDrawsOutsideAPassAndWithoutState)
{
    Graphics::GraphicsCommandList list;

    EXPECT_FALSE(list.Draw({3u}));
    EXPECT_EQ(list.Diagnostics().lastError,
              Graphics::GraphicsCommandError::RenderPassNotOpen);

    ASSERT_TRUE(list.BeginRenderPass(ColorPass(Graphics::SwapchainTextureHandle())));
    EXPECT_FALSE(list.Draw({3u}));
    EXPECT_EQ(list.Diagnostics().lastError,
              Graphics::GraphicsCommandError::PipelineNotSet);
    EXPECT_FALSE(list.SetBindingSet(FakeHandle<Graphics::BindingSetHandle>()));
    EXPECT_EQ(list.Diagnostics().lastError,
              Graphics::GraphicsCommandError::PipelineNotSet);

    ASSERT_TRUE(list.SetPipeline(FakeHandle<Graphics::PipelineHandle>()));
    EXPECT_FALSE(list.DrawIndexed({6u}));
    EXPECT_EQ(list.Diagnostics().lastError,
              Graphics::GraphicsCommandError::IndexBufferNotSet);
    EXPECT_FALSE(list.Draw({0u}));
    EXPECT_EQ(list.Diagnostics().lastError,
              Graphics::GraphicsCommandError::EmptyDraw);
    EXPECT_FALSE(list.SetVertexBuffer(
        FakeHandle<Graphics::BufferHandle>(),
        Graphics::GraphicsCommandList::kMaxVertexBufferSlots));
    EXPECT_EQ(list.Diagnostics().lastError,
              Graphics::GraphicsCommandError::VertexSlotOutOfRange);
    EXPECT_FALSE(list.SetPipeline({}));
    EXPECT_EQ(list.Diagnostics().lastError,
              Graphics::GraphicsCommandError::InvalidHandle);

    EXPECT_EQ(list.Diagnostics().rejectedCommandCount, 7u);
    // Begin plus the one pipeline that was accepted.
    EXPECT_EQ(list.Commands().size(), 2u);
}

TEST(GraphicsCommandList, PassStateDoesNotLeakIntoTheNextPass)
{
    Graphics::GraphicsCommandList list;
    const auto target = Graphics::SwapchainTextureHandle();

    ASSERT_TRUE(list.BeginRenderPass(ColorPass(target)));
    ASSERT_TRUE(list.SetPipeline(FakeHandle<Graphics::PipelineHandle>()));
    ASSERT_TRUE(list.EndRenderPass());
    ASSERT_TRUE(list.BeginRenderPass(ColorPass(target)));

    EXPECT_FALSE(list.Draw({3u}));
    EXPECT_EQ(list.Diagnostics().lastError,
              Graphics::GraphicsCommandError::PipelineNotSet);
}

TEST(GraphicsCommandList, RejectsBadPassesAndNesting)
{
    Graphics::GraphicsCommandList list;

    EXPECT_FALSE(list.BeginRenderPass({}));
    EXPECT_EQ(list.Diagnostics().lastError,
              Graphics::GraphicsCommandError::InvalidRenderPass);

    auto tooMany = ColorPass(Graphics::SwapchainTextureHandle());
    tooMany.colorCount = Graphics::kMaxColorAttachments + 1u;
    EXPECT_FALSE(list.BeginRenderPass(tooMany));

    auto missingTarget = ColorPass({});
    EXPECT_FALSE(list.BeginRenderPass(missingTarget));

    Graphics::GraphicsRenderPassDesc depthOnly{};
    depthOnly.depth.target = FakeHandle<Graphics::TextureHandle>();
    ASSERT_TRUE(list.BeginRenderPass(depthOnly));
    EXPECT_FALSE(list.BeginRenderPass(depthOnly));
    EXPECT_EQ(list.Diagnostics().lastError,
              Graphics::GraphicsCommandError::RenderPassAlreadyOpen);
}

TEST(GraphicsCommandList, CloseNeedsEveryPassEndedAndLocksTheList)
{
    Graphics::GraphicsCommandList list;
    ASSERT_TRUE(list.BeginRenderPass(ColorPass(Graphics::SwapchainTextureHandle())));

    EXPECT_FALSE(list.Close());
    EXPECT_EQ(list.Diagnostics().lastError,
              Graphics::GraphicsCommandError::RenderPassStillOpen);
    EXPECT_FALSE(list.IsClosed());

    ASSERT_TRUE(list.EndRenderPass());
    ASSERT_TRUE(list.Close());
    EXPECT_TRUE(list.IsClosed());
    EXPECT_FALSE(list.BeginRenderPass(ColorPass(Graphics::SwapchainTextureHandle())));
    EXPECT_EQ(list.Diagnostics().lastError,
              Graphics::GraphicsCommandError::ListClosed);

    list.Reset();
    EXPECT_FALSE(list.IsClosed());
    EXPECT_TRUE(list.Commands().empty());
    EXPECT_EQ(list.Diagnostics().rejectedCommandCount, 0u);
}

TEST(GraphicsCommandList, TimingScopesWrapPassesAndKeepTheirNames)
{
    Graphics::GraphicsCommandList list;
    ASSERT_TRUE(list.BeginTimingScope("Opaque"));
    EXPECT_TRUE(list.IsTimingScopeOpen());
    ASSERT_TRUE(list.BeginRenderPass(ColorPass(Graphics::SwapchainTextureHandle())));
    ASSERT_TRUE(list.EndRenderPass());
    ASSERT_TRUE(list.EndTimingScope());
    EXPECT_FALSE(list.IsTimingScopeOpen());
    ASSERT_TRUE(list.Close());

    const auto commands = list.Commands();
    ASSERT_EQ(commands.size(), 4u);
    const auto* begin = std::get_if<Graphics::BeginTimingScopeCommand>(&commands.front());
    ASSERT_NE(begin, nullptr);
    EXPECT_EQ(list.TimingScopeName(*begin), "Opaque");
    EXPECT_TRUE(std::holds_alternative<Graphics::EndTimingScopeCommand>(commands.back()));
    EXPECT_EQ(list.Diagnostics().timingScopeCount, 1u);
    EXPECT_EQ(list.Diagnostics().rejectedCommandCount, 0u);

    Graphics::BeginTimingScopeCommand foreign{99u};
    EXPECT_TRUE(list.TimingScopeName(foreign).empty());
}

TEST(GraphicsCommandList, TimingScopesStayOutsidePassesAndDoNotNest)
{
    Graphics::GraphicsCommandList list;
    EXPECT_FALSE(list.EndTimingScope());
    EXPECT_EQ(list.Diagnostics().lastError, Graphics::GraphicsCommandError::TimingScopeNotOpen);
    EXPECT_FALSE(list.BeginTimingScope(""));
    EXPECT_EQ(list.Diagnostics().lastError, Graphics::GraphicsCommandError::InvalidTimingScope);

    ASSERT_TRUE(list.BeginRenderPass(ColorPass(Graphics::SwapchainTextureHandle())));
    EXPECT_FALSE(list.BeginTimingScope("Inside"));
    EXPECT_EQ(list.Diagnostics().lastError,
              Graphics::GraphicsCommandError::TimingScopeInRenderPass);
    ASSERT_TRUE(list.EndRenderPass());

    ASSERT_TRUE(list.BeginTimingScope("Outer"));
    EXPECT_FALSE(list.BeginTimingScope("Inner"));
    EXPECT_EQ(list.Diagnostics().lastError, Graphics::GraphicsCommandError::TimingScopeAlreadyOpen);
    ASSERT_TRUE(list.BeginRenderPass(ColorPass(Graphics::SwapchainTextureHandle())));
    EXPECT_FALSE(list.EndTimingScope());
    ASSERT_TRUE(list.EndRenderPass());

    EXPECT_FALSE(list.Close());
    EXPECT_EQ(list.Diagnostics().lastError, Graphics::GraphicsCommandError::TimingScopeStillOpen);
    ASSERT_TRUE(list.EndTimingScope());
    EXPECT_TRUE(list.Close());

    list.Reset();
    EXPECT_FALSE(list.IsTimingScopeOpen());
    EXPECT_EQ(list.Diagnostics().timingScopeCount, 0u);
}

TEST(GraphicsCommandList, AnEmptyTimingScopeLeavesNoCommands)
{
    Graphics::GraphicsCommandList list;
    ASSERT_TRUE(list.BeginTimingScope("Nothing"));
    ASSERT_TRUE(list.EndTimingScope());
    EXPECT_TRUE(list.Commands().empty());
    EXPECT_EQ(list.Diagnostics().timingScopeCount, 0u);
    EXPECT_TRUE(list.Close());
}

TEST(GraphicsCommandList, NullBackendAcceptsTimedListsAndMeasuresNothing)
{
    auto backend = InitializedNullBackend();
    Graphics::GraphicsCommandList list;
    ASSERT_TRUE(list.BeginTimingScope("Frame"));
    ASSERT_TRUE(list.BeginRenderPass(ColorPass(Graphics::SwapchainTextureHandle())));
    ASSERT_TRUE(list.EndRenderPass());
    ASSERT_TRUE(list.EndTimingScope());
    ASSERT_TRUE(list.Close());

    backend.BeginFrame();
    EXPECT_TRUE(backend.Submit(list));
    backend.EndFrame();
    EXPECT_FALSE(backend.GpuTimings().supported);
}

TEST(GraphicsCommandList, MipGenerationStaysOutsidePasses)
{
    Graphics::GraphicsCommandList list;
    const auto texture = FakeHandle<Graphics::TextureHandle>();

    EXPECT_FALSE(list.GenerateMips({}));
    EXPECT_FALSE(list.GenerateMips(Graphics::SwapchainTextureHandle()));
    EXPECT_EQ(list.Diagnostics().lastError, Graphics::GraphicsCommandError::InvalidHandle);

    ASSERT_TRUE(list.BeginRenderPass(ColorPass(texture)));
    EXPECT_FALSE(list.GenerateMips(texture));
    EXPECT_EQ(list.Diagnostics().lastError,
              Graphics::GraphicsCommandError::MipGenerationInRenderPass);
    ASSERT_TRUE(list.EndRenderPass());

    ASSERT_TRUE(list.GenerateMips(texture));
    ASSERT_TRUE(list.Close());
    const auto* command = std::get_if<Graphics::GenerateMipsCommand>(&list.Commands().back());
    ASSERT_NE(command, nullptr);
    EXPECT_EQ(command->texture.index, texture.index);
}

TEST(GraphicsCommandList, TheSwapchainHasOnlyItsFirstMipAndLayer)
{
    Graphics::GraphicsCommandList list;
    auto pass = ColorPass(Graphics::SwapchainTextureHandle());
    pass.colors[0].mipLevel = 1u;
    EXPECT_FALSE(list.BeginRenderPass(pass));
    pass.colors[0].mipLevel = 0u;
    pass.colors[0].arrayLayer = 1u;
    EXPECT_FALSE(list.BeginRenderPass(pass));
    EXPECT_EQ(list.Diagnostics().lastError, Graphics::GraphicsCommandError::InvalidRenderPass);

    // Any other texture is checked against its shape when the list is submitted.
    auto face = ColorPass(FakeHandle<Graphics::TextureHandle>());
    face.colors[0].mipLevel = 2u;
    face.colors[0].arrayLayer = 5u;
    EXPECT_TRUE(list.BeginRenderPass(face));
}

TEST(GraphicsCommandList, SwapchainHandleNeverCollidesWithRegistryHandles)
{
    const auto swapchain = Graphics::SwapchainTextureHandle();
    EXPECT_TRUE(swapchain.IsValid());
    EXPECT_TRUE(Graphics::IsSwapchainTexture(swapchain));
    EXPECT_FALSE(Graphics::IsSwapchainTexture(FakeHandle<Graphics::TextureHandle>()));
}

TEST(GraphicsNullBackendSubmit, AcceptsAClosedListOfLiveResources)
{
    auto backend = InitializedNullBackend();
    const auto pipeline = CreateNullPipeline(backend);
    ASSERT_TRUE(pipeline.IsValid());

    Graphics::BufferDesc vertexDesc{};
    vertexDesc.debugName = "vertices";
    vertexDesc.sizeBytes = 36u;
    vertexDesc.usage = Graphics::BufferUsage::Vertex;
    const auto vertices = backend.CreateBuffer(vertexDesc);
    ASSERT_TRUE(vertices.IsValid());

    Graphics::GraphicsCommandList list;
    ASSERT_TRUE(list.BeginRenderPass(ColorPass(backend.GetSwapchainTexture())));
    ASSERT_TRUE(list.SetPipeline(pipeline));
    ASSERT_TRUE(list.SetVertexBuffer(vertices));
    ASSERT_TRUE(list.Draw({3u}));
    ASSERT_TRUE(list.EndRenderPass());
    ASSERT_TRUE(list.Close());

    EXPECT_TRUE(backend.Submit(list));
    EXPECT_EQ(backend.GetLastSubmitFailure(), Graphics::GraphicsSubmitFailure::None);
    EXPECT_EQ(backend.GetSubmittedListCountForTesting(), 1u);
    EXPECT_EQ(backend.GetSubmittedDrawCountForTesting(), 1u);
}

TEST(GraphicsNullBackendSubmit, RefusesOpenListsAndDeadResources)
{
    auto backend = InitializedNullBackend();
    const auto pipeline = CreateNullPipeline(backend);

    Graphics::GraphicsCommandList open;
    EXPECT_FALSE(backend.Submit(open));
    EXPECT_EQ(backend.GetLastSubmitFailure(),
              Graphics::GraphicsSubmitFailure::ListNotClosed);

    Graphics::GraphicsCommandList stale;
    ASSERT_TRUE(stale.BeginRenderPass(ColorPass(backend.GetSwapchainTexture())));
    ASSERT_TRUE(stale.SetPipeline(pipeline));
    ASSERT_TRUE(stale.Draw({3u}));
    ASSERT_TRUE(stale.EndRenderPass());
    ASSERT_TRUE(stale.Close());
    backend.DestroyPipeline(pipeline);

    EXPECT_FALSE(backend.Submit(stale));
    EXPECT_EQ(backend.GetLastSubmitFailure(),
              Graphics::GraphicsSubmitFailure::UnknownResource);
    EXPECT_EQ(backend.GetSubmittedListCountForTesting(), 0u);
}

TEST(GraphicsNullBackendSubmit, HeadlessBackendHasNoSwapchainToTarget)
{
    auto backend = InitializedNullBackend(true);
    EXPECT_FALSE(backend.GetSwapchainTexture().IsValid());

    Graphics::GraphicsCommandList list;
    ASSERT_TRUE(list.BeginRenderPass(ColorPass(Graphics::SwapchainTextureHandle())));
    ASSERT_TRUE(list.EndRenderPass());
    ASSERT_TRUE(list.Close());

    EXPECT_FALSE(backend.Submit(list));
    EXPECT_EQ(backend.GetLastSubmitFailure(),
              Graphics::GraphicsSubmitFailure::UnknownResource);
}

TEST(GraphicsNullBackendSubmit, PassesDrawIntoMipsAndLayersTheTargetHas)
{
    auto backend = InitializedNullBackend();
    Graphics::TextureDesc desc{};
    desc.width = 8u;
    desc.height = 8u;
    desc.mipLevels = 4u;
    desc.arrayLayers = 6u;
    desc.dimension = Graphics::TextureDimension::Cube;
    desc.format = Graphics::ResourceFormat::Rgba16Float;
    desc.usage = Graphics::TextureUsageFlags::RenderTarget;
    const auto cube = backend.CreateTexture(desc);
    ASSERT_TRUE(cube.IsValid());

    const auto submitPass = [&](std::uint16_t mip, std::uint16_t layer)
    {
        auto pass = ColorPass(cube);
        pass.colors[0].mipLevel = mip;
        pass.colors[0].arrayLayer = layer;
        Graphics::GraphicsCommandList list;
        EXPECT_TRUE(list.BeginRenderPass(pass));
        EXPECT_TRUE(list.EndRenderPass());
        EXPECT_TRUE(list.Close());
        return backend.Submit(list);
    };
    EXPECT_TRUE(submitPass(3u, 5u));
    EXPECT_FALSE(submitPass(4u, 0u));
    EXPECT_EQ(backend.GetLastSubmitFailure(),
              Graphics::GraphicsSubmitFailure::InvalidRenderTarget);
    EXPECT_FALSE(submitPass(0u, 6u));
    EXPECT_EQ(backend.GetLastSubmitFailure(),
              Graphics::GraphicsSubmitFailure::InvalidRenderTarget);
}

TEST(GraphicsNullBackendSubmit, DepthPassesDrawIntoLayersTheArrayHas)
{
    auto backend = InitializedNullBackend();
    Graphics::TextureDesc desc{};
    desc.width = 8u;
    desc.height = 8u;
    desc.arrayLayers = 4u;
    desc.dimension = Graphics::TextureDimension::Texture2DArray;
    desc.format = Graphics::ResourceFormat::Depth32Float;
    desc.usage = Graphics::TextureUsageFlags::DepthStencil | Graphics::TextureUsageFlags::Sampled;
    const auto array = backend.CreateTexture(desc);
    ASSERT_TRUE(array.IsValid());

    const auto submitPass = [&](Graphics::TextureHandle target, std::uint16_t layer)
    {
        Graphics::GraphicsRenderPassDesc pass{};
        pass.depth.target = target;
        pass.depth.load = Graphics::GraphicsLoadOp::Clear;
        pass.depth.arrayLayer = layer;
        Graphics::GraphicsCommandList list;
        EXPECT_TRUE(list.BeginRenderPass(pass));
        EXPECT_TRUE(list.EndRenderPass());
        EXPECT_TRUE(list.Close());
        return backend.Submit(list);
    };
    EXPECT_TRUE(submitPass(array, 3u));
    EXPECT_FALSE(submitPass(array, 4u));
    EXPECT_EQ(backend.GetLastSubmitFailure(),
              Graphics::GraphicsSubmitFailure::InvalidRenderTarget);

    // A plain depth texture has only layer 0.
    desc.arrayLayers = 1u;
    desc.dimension = Graphics::TextureDimension::Texture2D;
    const auto plain = backend.CreateTexture(desc);
    ASSERT_TRUE(plain.IsValid());
    EXPECT_TRUE(submitPass(plain, 0u));
    EXPECT_FALSE(submitPass(plain, 1u));

    // The swapchain's depth is never layered.
    Graphics::GraphicsRenderPassDesc swapchain{};
    swapchain.depth.target = Graphics::SwapchainTextureHandle();
    swapchain.depth.arrayLayer = 1u;
    Graphics::GraphicsCommandList list;
    EXPECT_FALSE(list.BeginRenderPass(swapchain));
}

TEST(GraphicsNullBackendSubmit, MipsAreMadeOnlyForSampledTargetsWithMips)
{
    auto backend = InitializedNullBackend();
    Graphics::TextureDesc desc{};
    desc.width = 8u;
    desc.height = 8u;
    desc.mipLevels = 4u;
    desc.format = Graphics::ResourceFormat::Rgba16Float;
    desc.usage = Graphics::TextureUsageFlags::RenderTarget |
                 Graphics::TextureUsageFlags::Sampled;
    const auto mipped = backend.CreateTexture(desc);
    desc.mipLevels = 1u;
    const auto single = backend.CreateTexture(desc);
    desc.mipLevels = 4u;
    desc.usage = Graphics::TextureUsageFlags::RenderTarget;
    const auto unsampled = backend.CreateTexture(desc);
    ASSERT_TRUE(mipped.IsValid() && single.IsValid() && unsampled.IsValid());

    const auto submitMips = [&](Graphics::TextureHandle texture)
    {
        Graphics::GraphicsCommandList list;
        EXPECT_TRUE(list.GenerateMips(texture));
        EXPECT_TRUE(list.Close());
        return backend.Submit(list);
    };
    EXPECT_TRUE(submitMips(mipped));
    EXPECT_FALSE(submitMips(single));
    EXPECT_EQ(backend.GetLastSubmitFailure(),
              Graphics::GraphicsSubmitFailure::CannotGenerateMips);
    EXPECT_FALSE(submitMips(unsampled));
    EXPECT_EQ(backend.GetLastSubmitFailure(),
              Graphics::GraphicsSubmitFailure::CannotGenerateMips);
    backend.DestroyTexture(mipped);
    EXPECT_FALSE(submitMips(mipped));
    EXPECT_EQ(backend.GetLastSubmitFailure(),
              Graphics::GraphicsSubmitFailure::UnknownResource);
}

TEST(GraphicsNullBackendSubmit, UninitializedBackendRefusesSubmit)
{
    Graphics::NullGraphicsBackend backend;
    Graphics::GraphicsCommandList list;
    ASSERT_TRUE(list.Close());

    EXPECT_FALSE(backend.Submit(list));
    EXPECT_EQ(backend.GetLastSubmitFailure(),
              Graphics::GraphicsSubmitFailure::BackendNotInitialized);
}
