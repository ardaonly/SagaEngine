// SPDX-License-Identifier: MPL-2.0
/// @file SagaGraphicsCommandListGpuTests.cpp
/// @brief A GraphicsCommandList replayed by the Diligent backend draws the same
///        pixels as the native draw it replaces.

#include "BindingGpuTestFixture.h"

#include "SagaEngine/Graphics/Commands/GraphicsCommandList.h"

using namespace SagaEngine::Render::Backend;

namespace
{

namespace Graphics = SagaEngine::Graphics;

struct TexturedQuadScene
{
    Graphics::PipelineHandle pipeline{};
    Graphics::BindingSetHandle bindingSet{};
    Graphics::BufferHandle vertices{};
    Graphics::BufferHandle indices{};
};

Graphics::GraphicsRenderPassDesc SwapchainPass(
    Graphics::TextureHandle swapchain,
    Graphics::GraphicsLoadOp load,
    std::array<float, 4> clearColor = {0.0f, 0.0f, 0.0f, 1.0f})
{
    Graphics::GraphicsRenderPassDesc desc{};
    desc.colorCount = 1u;
    desc.colors[0].target = swapchain;
    desc.colors[0].load = load;
    desc.colors[0].clearColor = clearColor;
    return desc;
}

void RecordQuad(
    Graphics::GraphicsCommandList& list,
    Graphics::TextureHandle swapchain,
    const TexturedQuadScene& scene)
{
    ASSERT_TRUE(list.BeginRenderPass(
        SwapchainPass(swapchain, Graphics::GraphicsLoadOp::Load)));
    ASSERT_TRUE(list.SetPipeline(scene.pipeline));
    ASSERT_TRUE(list.SetBindingSet(scene.bindingSet));
    ASSERT_TRUE(list.SetVertexBuffer(scene.vertices));
    ASSERT_TRUE(list.SetIndexBuffer(scene.indices));
    ASSERT_TRUE(list.DrawIndexed({6u}));
    ASSERT_TRUE(list.EndRenderPass());
    ASSERT_TRUE(list.Close());
}

} // namespace

class CommandListGPU : public BindingGPU
{
protected:
    [[nodiscard]] TexturedQuadScene CreateRedQuad(DiligentBackend& gfx)
    {
        TexturedQuadScene scene{};
        const auto texture = CreateNativeTexture(gfx, SolidTexture(255u, 0u, 0u));
        const auto sampler = CreateNativeSampler(gfx, true, false);
        const auto layout = gfx.CreateBindingLayout(MakeNativeAlbedoBindingLayout());
        scene.pipeline = CreateNativeAlbedoPipeline(gfx, layout);
        scene.bindingSet =
            gfx.CreateBindingSet(MakeNativeAlbedoBindingSet(layout, texture, sampler));
        scene.vertices = CreateNativeTexturedVertexBuffer(gfx, TexturedQuadVertices());
        scene.indices = CreateNativeQuadIndexBuffer(gfx);
        return scene;
    }

    [[nodiscard]] RenderFrameCapture SubmitAndCapture(
        DiligentBackend& gfx,
        const Graphics::GraphicsCommandList& list,
        bool* submitted)
    {
        RenderFrameCapture capture{};
        m_Backend.BeginFrame();
        *submitted = gfx.Submit(list);
        const auto result = m_Backend.CaptureCurrentColorFrame(capture);
        m_Backend.EndFrame();
        EXPECT_EQ(result, RenderCaptureResult::kSuccess);
        return capture;
    }
};

TEST_F(CommandListGPU, RecordedQuadMatchesTheNativeDrawPixelForPixel)
{
    auto gfx = CreateNativeGraphicsBackend();
    const auto scene = CreateRedQuad(*gfx);
    ASSERT_TRUE(scene.bindingSet.IsValid());

    bool nativeSubmitted = false;
    const auto native = DrawResolvedTextured(
        *gfx,
        scene.pipeline,
        scene.bindingSet,
        &nativeSubmitted);
    ASSERT_TRUE(nativeSubmitted);

    Graphics::GraphicsCommandList list;
    RecordQuad(list, gfx->GetSwapchainTexture(), scene);
    bool submitted = false;
    const auto recorded = SubmitAndCapture(*gfx, list, &submitted);

    ASSERT_TRUE(submitted);
    EXPECT_EQ(gfx->GetLastSubmitFailure(), Graphics::GraphicsSubmitFailure::None);
    ExpectCenterColor(recorded, Red());
    ASSERT_EQ(recorded.width, native.width);
    ASSERT_EQ(recorded.height, native.height);
    ASSERT_EQ(recorded.pixels.size(), native.pixels.size());
    EXPECT_TRUE(recorded.pixels == native.pixels)
        << "recorded draw differs from the native draw";
}

TEST_F(CommandListGPU, ClearLoadOpPaintsTheSwapchain)
{
    auto gfx = CreateNativeGraphicsBackend();
    Graphics::GraphicsCommandList list;
    ASSERT_TRUE(list.BeginRenderPass(SwapchainPass(
        gfx->GetSwapchainTexture(),
        Graphics::GraphicsLoadOp::Clear,
        {0.0f, 0.0f, 1.0f, 1.0f})));
    ASSERT_TRUE(list.EndRenderPass());
    ASSERT_TRUE(list.Close());

    bool submitted = false;
    const auto capture = SubmitAndCapture(*gfx, list, &submitted);

    ASSERT_TRUE(submitted);
    ExpectCenterColor(capture, Blue());
    EXPECT_TRUE(SagaTests::Render::ColorNear(
        SagaTests::Render::PixelAt(capture, 2u, 2u),
        Blue(),
        12u));
}

TEST_F(CommandListGPU, SubmitOutsideAFrameDoesNothing)
{
    auto gfx = CreateNativeGraphicsBackend();
    const auto scene = CreateRedQuad(*gfx);
    Graphics::GraphicsCommandList list;
    RecordQuad(list, gfx->GetSwapchainTexture(), scene);

    EXPECT_FALSE(gfx->Submit(list));
    EXPECT_EQ(gfx->GetLastSubmitFailure(), Graphics::GraphicsSubmitFailure::FrameNotOpen);
}

TEST_F(CommandListGPU, DestroyedResourceStopsTheWholeListBeforeAnyWork)
{
    auto gfx = CreateNativeGraphicsBackend();
    const auto scene = CreateRedQuad(*gfx);

    Graphics::GraphicsCommandList list;
    ASSERT_TRUE(list.BeginRenderPass(SwapchainPass(
        gfx->GetSwapchainTexture(),
        Graphics::GraphicsLoadOp::Clear,
        {0.0f, 0.0f, 1.0f, 1.0f})));
    ASSERT_TRUE(list.SetPipeline(scene.pipeline));
    ASSERT_TRUE(list.SetBindingSet(scene.bindingSet));
    ASSERT_TRUE(list.SetVertexBuffer(scene.vertices));
    ASSERT_TRUE(list.SetIndexBuffer(scene.indices));
    ASSERT_TRUE(list.DrawIndexed({6u}));
    ASSERT_TRUE(list.EndRenderPass());
    ASSERT_TRUE(list.Close());
    gfx->DestroyBuffer(scene.vertices);

    bool submitted = true;
    const auto capture = SubmitAndCapture(*gfx, list, &submitted);

    EXPECT_FALSE(submitted);
    EXPECT_EQ(gfx->GetLastSubmitFailure(),
              Graphics::GraphicsSubmitFailure::UnknownResource);
    // The clear in the same list must not have run either.
    EXPECT_FALSE(SagaTests::Render::ColorNear(
        SagaTests::Render::PixelAt(capture, 2u, 2u),
        Blue(),
        12u));
}
