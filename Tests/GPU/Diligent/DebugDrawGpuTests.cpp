// SPDX-License-Identifier: MPL-2.0
#include "DiligentGpuTestFixture.h"
#include "SagaEngine/DebugDraw/DebugDraw.h"

namespace
{
namespace DD = SagaEngine::DebugDraw;
using SagaEngine::Render::Scene::RenderView;
using SagaTests::Render::PixelAt;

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

TEST_F(DiligentGPU, DebugAxialShapesAndScreenPathReachTheFramebuffer)
{
    DD::Recorder draw;
    ASSERT_TRUE(draw.BeginFrame(0));
    draw.Cylinder({-.55f,-.45f,.5f},{-.55f,.45f,.5f},.18f,{.color={1,0,0}, .filled=true});
    draw.Cone({.55f,-.45f,.5f},{.55f,.45f,.5f},.3f,{.color={0,1,0}, .filled=true});
    draw.Arrow({-.35f,0,.5f},{.35f,0,.5f},{.color={0,0,1}, .width=6});
    const DD::Vec2 line[]{{20,20},{160,20},{240,40}};
    draw.Polyline2D(line,{.color={1,1,0}, .width=6});
    RenderView view;
    view.debugDraw = draw.Seal();
    const auto pixels = RenderAndCapture({},view);
    ASSERT_EQ(pixels.width,kWidth);
    EXPECT_GT(PixelAt(pixels,72,120).r,80u);
    EXPECT_GT(PixelAt(pixels,248,120).g,80u);
    EXPECT_GT(PixelAt(pixels,160,120).b,185u);
    EXPECT_GT(PixelAt(pixels,100,20).g,185u);
}
} // namespace
