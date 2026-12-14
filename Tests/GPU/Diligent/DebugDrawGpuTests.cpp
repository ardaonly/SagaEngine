// SPDX-License-Identifier: MPL-2.0
#include "DiligentGpuTestFixture.h"
#include "SagaEngine/DebugDraw/DebugDraw.h"
#include "SagaEngine/Render/Debug/DebugDrawBatch.h"

#include <algorithm>

namespace
{
namespace DD = SagaEngine::DebugDraw;
using SagaEngine::Render::Scene::RenderView;
using SagaTests::Render::PixelAt;

TEST(DebugDrawBatch, ClipsBeforeExtrusionAndGroupsByDepth)
{
    DD::Recorder draw;
    ASSERT_TRUE(draw.BeginFrame(0));
    for (int i = 0; i < 100; ++i)
        draw.Line({-.8f,0,-1},{.8f,0,1}, {.width = 4, .depth = DD::Depth::XRay});
    draw.Line({0,0,-2},{1,0,-1});
    draw.Rect2D({10,20},{30,40},{.filled = true});
    SagaEngine::Render::Debug::Batches batches;
    const auto frame = draw.Seal();
    ASSERT_TRUE(frame);
    batches.Build(*frame, SagaEngine::Math::Mat4::Identity(), 320, 240);
    ASSERT_EQ(batches.tested.size(), 600u);
    EXPECT_EQ(batches.hidden.size(), 600u);
    EXPECT_EQ(batches.screen.size(), 6u);
    EXPECT_TRUE(batches.overlay.empty());
    float nearest = 1, farthest = 0;
    for (const auto& v : batches.tested)
    {
        nearest = std::min(nearest,v.z);
        farthest = std::max(farthest,v.z);
        EXPECT_GE(v.x,-.0001f);
    }
    EXPECT_FLOAT_EQ(nearest,0.f);
    EXPECT_FLOAT_EQ(farthest,1.f);
    EXPECT_NEAR(std::abs(batches.tested.front().y), 4.f/240.f, .0001f);
}

TEST_F(DiligentGPU, DebugOnlyViewProducesWorldAndScreenPixels)
{
    DD::Recorder draw;
    ASSERT_TRUE(draw.BeginFrame(0, {160,120}));
    draw.Capsule({-.45f,0,.5f},{.45f,0,.5f},.18f, {.color = {0,0,1}, .filled = true});
    draw.Rect2D({8,8},{32,32}, {.color = {1,0,0}, .filled = true});
    draw.Circle2D({130,90}, 9, {.color = {0,1,0}, .filled = true});
    RenderView view;
    view.debugDraw = draw.Seal();
    const auto pixels = RenderAndCapture({}, view);
    ASSERT_EQ(pixels.width, kWidth);
    EXPECT_GT(PixelAt(pixels,160,120).b, 80u);
    EXPECT_GT(PixelAt(pixels,40,40).r, 185u);
    EXPECT_GT(PixelAt(pixels,260,180).g, 185u);
    view.Reset();
    EXPECT_FALSE(view.debugDraw);
}

TEST_F(DiligentGPU, DebugDepthAndOverlayRespectOcclusion)
{
    DD::Recorder draw;
    ASSERT_TRUE(draw.BeginFrame(0));
    draw.Aabb({0,0,.35f},{.5f,.5f,.05f}, {.color = {0,0,1}, .filled = true});
    draw.Line({-.8f,.2f,.8f},{.8f,.2f,.8f}, {.color = {1,0,0}, .width = 10});
    draw.Line({-.8f,-.2f,.8f},{.8f,-.2f,.8f},
              {.color = {0,1,0}, .width = 10, .depth = DD::Depth::Overlay});
    RenderView view;
    view.debugDraw = draw.Seal();
    const auto pixels = RenderAndCapture({}, view);
    ASSERT_EQ(pixels.width, kWidth);
    EXPECT_LT(PixelAt(pixels,160,96).r, 40u);
    EXPECT_GT(PixelAt(pixels,160,96).b, 75u);
    EXPECT_GT(PixelAt(pixels,160,144).g, 185u);
    EXPECT_GT(PixelAt(pixels,50,96).r, 185u);
}
TEST_F(DiligentGPU, DebugScreenPassRunsAfterToneMapping)
{
    DD::Recorder draw;
    ASSERT_TRUE(draw.BeginFrame(0));
    draw.Line2D({0,120},{320,120}, {.color = {1,0,0}, .width = 8});
    RenderView view;
    view.environment.post.toneMapper = SagaEngine::Render::Scene::ToneMapper::Aces;
    view.debugDraw = draw.Seal();
    const auto pixels = RenderAndCapture({}, view);
    ASSERT_EQ(pixels.width,kWidth);
    EXPECT_GT(PixelAt(pixels,160,120).r,245u);
    EXPECT_LT(PixelAt(pixels,160,120).g,25u);
}
} // namespace
