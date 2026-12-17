// SPDX-License-Identifier: MPL-2.0
#include "SagaEngine/DebugDraw/DebugDraw.h"
#include "SagaEngine/DebugDraw/DebugDrawBatch.h"
#include <gtest/gtest.h>
#include <algorithm>
#include <cmath>
#include <limits>
#include <thread>

namespace SagaEngine::DebugDraw
{
TEST(DebugDraw, OwnsSnapshotsAcrossFramesAndRecorderDestruction)
{
    Snapshot first;
    {
        Recorder draw;
        EXPECT_FALSE(draw.BeginFrame(-1));
        ASSERT_TRUE(draw.BeginFrame(0));
        EXPECT_FALSE(draw.BeginFrame(.1f));
        EXPECT_TRUE(draw.Line2D({0,0},{10,20}));
        EXPECT_TRUE(draw.Sphere({},1,{.seconds = .5f}));
        first = draw.Seal();
        ASSERT_TRUE(first);
        EXPECT_FALSE(draw.Line({},{}));
        ASSERT_TRUE(draw.BeginFrame(.25f));
        const auto second = draw.Seal();
        ASSERT_TRUE(second);
        EXPECT_EQ(second->commands.size(),1u);
        ASSERT_TRUE(draw.BeginFrame(.25f));
        EXPECT_FALSE(draw.Seal());
    }
    ASSERT_EQ(first->commands.size(),2u);
    EXPECT_FLOAT_EQ(first->commands.back().style.seconds,.5f);
}

TEST(DebugDraw, FiltersBeforeBudgetAndRejectsInvalidGeometry)
{
    Recorder draw(1);
    draw.SetMask(static_cast<std::uint32_t>(Category::General));
    ASSERT_TRUE(draw.BeginFrame(0));
    EXPECT_FALSE(draw.Line({}, {}, {.category=Category::Audio}));
    EXPECT_FALSE(draw.Line({std::numeric_limits<float>::infinity(),0,0},{}));
    EXPECT_FALSE(draw.Aabb({},{-1,1,1}));
    EXPECT_TRUE(draw.Ray({}, {2,0,0}, 5));
    EXPECT_FALSE(draw.Circle2D({},1));
    const auto frame = draw.Seal();
    ASSERT_TRUE(frame);
    EXPECT_EQ(frame->dropped,3u);
    ASSERT_EQ(frame->commands.size(),1u);
    EXPECT_EQ(frame->commands.front().b.x,5.f);
    draw.SetEnabled(false);
    EXPECT_FALSE(draw.BeginFrame(0));
}

TEST(DebugDraw, ConcurrentProducersShareOneBudget)
{
    Recorder draw(300);
    ASSERT_TRUE(draw.BeginFrame(0));
    const auto record = [&] {
        for (int i=0; i<200; ++i) draw.Line({}, {float(i),1,0});
    };
    std::thread worker(record);
    record();
    worker.join();
    const auto frame = draw.Seal();
    ASSERT_TRUE(frame);
    EXPECT_EQ(frame->commands.size(),300u);
    EXPECT_EQ(frame->dropped,100u);
}

TEST(DebugDrawBatch, ClipsBeforeExtrusionAndGroupsByDepth)
{
    Recorder draw;
    ASSERT_TRUE(draw.BeginFrame(0));
    for (int i = 0; i < 100; ++i)
        draw.Line({-.8f,0,-1},{.8f,0,1}, {.width = 4, .depth = Depth::XRay});
    draw.Line({0,0,-2},{1,0,-1});
    draw.Rect2D({10,20},{30,40},{.filled = true});
    Batches batches;
    const auto frame = draw.Seal();
    ASSERT_TRUE(frame);
    batches.Build(*frame, Math::Mat4::Identity(), 320, 240);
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

TEST(DebugDrawBatch, FiniteGeometryForSpheresAndVerticalCapsules)
{
    Recorder draw;
    ASSERT_TRUE(draw.BeginFrame(0));
    ASSERT_TRUE(draw.Sphere({0,0,.5f},.2f,{.filled = true}));
    ASSERT_TRUE(draw.Capsule({0,-.25f,.5f},{0,.25f,.5f},.1f,{.filled = true}));
    const auto frame = draw.Seal();
    ASSERT_TRUE(frame);
    Batches batches;
    batches.Build(*frame, Math::Mat4::Identity(),320,240);
    float extent = 0;
    float radius = 0;
    for (const auto& vertex : batches.tested)
    {
        ASSERT_TRUE(std::isfinite(vertex.x) && std::isfinite(vertex.y) && std::isfinite(vertex.z));
        extent = std::max(extent,std::abs(vertex.y));
        radius = std::max(radius,std::abs(vertex.x));
    }
    EXPECT_NEAR(radius,.2f,1.e-5f);
    EXPECT_NEAR(extent,.35f,1.e-5f);
    EXPECT_EQ(batches.dropped,0u);
}

TEST(DebugDrawBatch, PreservesPerspectiveWAndNormalizesLongRays)
{
    Recorder draw;
    ASSERT_TRUE(draw.BeginFrame(0));
    EXPECT_FALSE(draw.Ray({}, {}, 1));
    ASSERT_TRUE(draw.Ray({0,0,-2}, {1.e30f,0,0}, 1));
    const auto frame = draw.Seal();
    ASSERT_TRUE(frame);
    EXPECT_FLOAT_EQ(frame->commands.front().b.x,1.f);
    Batches batches;
    batches.Build(*frame, Math::Mat4::PerspectiveRH_ZO(1.f,1.f,.1f,10.f),256,256);
    ASSERT_EQ(batches.tested.size(),6u);
    for (const auto& vertex : batches.tested) EXPECT_FLOAT_EQ(vertex.w,2.f);
    batches.Build(*frame, Math::Mat4::Identity(),0,256);
    EXPECT_TRUE(batches.tested.empty());
}

TEST(DebugDraw, CompositeCommandsRejectPartialInputAndOwnTheirPoints)
{
    Recorder draw(4);
    ASSERT_TRUE(draw.BeginFrame(0));
    Vec3 points[]{{0,0,.5f},{1,0,.5f},{0,1,.5f}};
    ASSERT_TRUE(draw.Polyline(points, {}, true));
    points[0].x = 50;
    EXPECT_FALSE(draw.Axes({},Math::Quat::Identity(),1));
    EXPECT_TRUE(draw.Line({},Vec3::Right()));
    auto frame = draw.Seal();
    ASSERT_TRUE(frame);
    ASSERT_EQ(frame->commands.size(),4u);
    EXPECT_EQ(frame->commands[2].b.x,0.f);
    EXPECT_EQ(frame->dropped,3u);

    ASSERT_TRUE(draw.BeginFrame(0));
    points[2].z = std::numeric_limits<float>::quiet_NaN();
    EXPECT_FALSE(draw.Polyline(points));
    EXPECT_FALSE(draw.Arrow({},{}));
    EXPECT_FALSE(draw.Cylinder({},Vec3::Right(),-1));
    EXPECT_FALSE(draw.Cone({}, {},1));
    EXPECT_FALSE(draw.Grid({}, {},1,0));
    const Vec2 screen[]{{10,10},{20,20},{30,10}};
    ASSERT_TRUE(draw.Polyline2D(screen,{.seconds=.5f}));
    frame = draw.Seal();
    ASSERT_TRUE(frame);
    ASSERT_EQ(frame->commands.size(),2u);
    EXPECT_EQ(frame->commands[0].shape,Shape::Line2D);
    ASSERT_TRUE(draw.BeginFrame(.5f));
    EXPECT_FALSE(draw.Seal());
}

TEST(DebugDraw, FrustumMatchesProjectedCornersAndRejectsSingularMatrices)
{
    const auto view = Math::Mat4::LookAtRH({4,2,5},{},Vec3::Up());
    const auto vp = Math::Mat4::PerspectiveRH_ZO(1.f,1.5f,.2f,12.f)*view;
    std::array<Vec3,8> corners{};
    ASSERT_TRUE(Math::FrustumCornersZO(vp,corners));
    for (std::size_t i=0; i<8; ++i)
    {
        const auto p = vp.TransformPointHomogeneous(corners[i]);
        ASSERT_GT(p[3],0);
        EXPECT_NEAR(p[0]/p[3], i%4 == 1 || i%4 == 2 ? 1.f : -1.f, 1.e-4f);
        EXPECT_NEAR(p[1]/p[3], i%4 >= 2 ? 1.f : -1.f, 1.e-4f);
        EXPECT_NEAR(p[2]/p[3], i >= 4 ? 1.f : 0.f, 1.e-4f);
    }
    const auto first = corners[0];
    const auto singular = Math::Mat4::FromScale({0,1,1});
    EXPECT_FALSE(Math::FrustumCornersZO(singular,corners));
    EXPECT_FLOAT_EQ((first-corners[0]).LengthSq(),0.f);
    Recorder draw;
    ASSERT_TRUE(draw.BeginFrame(0));
    EXPECT_FALSE(draw.Frustum(singular));
    ASSERT_TRUE(draw.Frustum(vp));
    const auto frame = draw.Seal();
    ASSERT_TRUE(frame);
    ASSERT_EQ(frame->commands.size(),12u);
    for (std::size_t i=0; i<4; ++i)
        EXPECT_NEAR((frame->commands[8+i].b-corners[i+4]).Length(),0.f,1.e-5f);
}

TEST(DebugDrawBatch, BatchesAxialSolidsAndWireframesInBothDepthPasses)
{
    for (const bool solid : {false,true})
    {
        Recorder draw;
        ASSERT_TRUE(draw.BeginFrame(0));
        const Style style{.depth=Depth::XRay, .filled=solid};
        ASSERT_TRUE(draw.Cylinder({-.5f,-.5f,.5f},{-.5f,.5f,.5f},.15f,style));
        ASSERT_TRUE(draw.Cone({.5f,-.5f,.5f},{.5f,.5f,.5f},.18f,style));
        ASSERT_TRUE(draw.Arrow({-.7f,0,.5f},{.7f,0,.5f},style));
        const auto frame = draw.Seal();
        ASSERT_TRUE(frame);
        Batches b;
        b.Build(*frame,Math::Mat4::Identity(),640,480);
        ASSERT_FALSE(b.tested.empty());
        EXPECT_EQ(b.tested.size(),b.hidden.size());
        EXPECT_EQ(b.tested.size()%3,0u);
        EXPECT_TRUE(b.screen.empty());
        for (const auto& v : b.tested)
            EXPECT_TRUE(std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z));
    }
}

TEST(DebugDraw, GridAndAxesUseLocalSpace)
{
    Recorder draw(13);
    ASSERT_TRUE(draw.BeginFrame(0));
    const auto q = Math::Quat::FromAxisAngle(Vec3::Back(),1.57079633f);
    ASSERT_TRUE(draw.Grid({},q,.5f,2));
    ASSERT_TRUE(draw.Axes({},q,2));
    const auto frame = draw.Seal();
    ASSERT_TRUE(frame);
    ASSERT_EQ(frame->commands.size(),13u);
    EXPECT_NEAR(frame->commands[0].a.y,-1.f,1.e-5f);
    EXPECT_NEAR(frame->commands[10].b.y,2.f,1.e-5f);
    EXPECT_NEAR(frame->commands[11].b.x,-2.f,1.e-5f);
    EXPECT_NEAR(frame->commands[12].b.z,2.f,1.e-5f);
}

TEST(DebugDrawBatch, TrianglesPreserveVerticesDepthAndWireEdges)
{
    Recorder draw;
    ASSERT_TRUE(draw.BeginFrame(0));
    constexpr Vec3 a{-.6f,-.4f,.3f}, b{.5f,-.4f,.4f}, c{0,.8f,.5f};
    EXPECT_FALSE(draw.Triangle(a, b, a));
    EXPECT_FALSE(draw.Triangle(a, b, {0, 0, std::numeric_limits<float>::infinity()}));
    ASSERT_TRUE(draw.Triangle(a, b, c, {.depth = Depth::XRay, .filled = true}));
    ASSERT_TRUE(draw.Triangle(c, a, b, {.depth = Depth::Overlay}));
    const auto frame = draw.Seal();
    ASSERT_TRUE(frame);
    Batches batches;
    batches.Build(*frame, Math::Mat4::Identity(), 640, 480);
    ASSERT_EQ(batches.tested.size(), 3u);
    EXPECT_FLOAT_EQ(batches.tested[0].x, a.x);
    EXPECT_FLOAT_EQ(batches.tested[1].z, b.z);
    EXPECT_FLOAT_EQ(batches.tested[2].y, c.y);
    EXPECT_EQ(batches.hidden.size(), 3u);
    EXPECT_EQ(batches.overlay.size(), 18u);
    EXPECT_EQ(batches.dropped, 2u);
}

TEST(DebugDraw, LabelsOwnUtf8AndShareCapacityFiltersAndLifetime)
{
    Recorder draw(2);
    ASSERT_TRUE(draw.BeginFrame(0));
    // Spell out the UTF-8 bytes so the test is independent of the compiler's code page.
    constexpr char label[] = "\xc3\x96l\xc3\xa7\xc3\xbcm";
    std::string text = label;
    ASSERT_TRUE(draw.Text3D({}, text, {.category = Category::Physics, .seconds = .5f}));
    text.clear();
    ASSERT_TRUE(draw.Line({}, {1,0,0}));
    EXPECT_FALSE(draw.Text2D({}, "full"));
    const auto frame = draw.Seal();
    ASSERT_TRUE(frame);
    ASSERT_EQ(frame->labels.size(), 1u);
    EXPECT_EQ(frame->dropped, 1u);
    EXPECT_EQ(frame->labels[0].utf8, label);
    ASSERT_TRUE(draw.BeginFrame(.25f));
    ASSERT_TRUE(draw.Text2D({}, "once"));
    EXPECT_FALSE(draw.Line({}, {}));
    const auto next = draw.Seal();
    ASSERT_TRUE(next);
    EXPECT_EQ(next->labels.size(), 2u);
    ASSERT_TRUE(draw.BeginFrame(.25f));
    EXPECT_FALSE(draw.Seal());
    ASSERT_TRUE(draw.BeginFrame(0));
    EXPECT_TRUE(draw.Text2D({}, "filtered"));
    draw.SetMask(static_cast<unsigned>(Category::Physics));
    EXPECT_FALSE(draw.Text2D({}, "disabled"));
    EXPECT_FALSE(draw.Seal());
    EXPECT_EQ(frame->labels[0].utf8, label);
}

TEST(DebugDrawBatch, TextDecodesUtf8AndUsesLogicalPixelsWithFallback)
{
    Font font;
    font.lineHeight = 16;
    font.glyphs[U'\u011f'] = {{0,0},{8,13},{.25f,0},{.5f,1},9};
    font.glyphs[U'?'] = {{0,0},{6,13},{.5f,0},{.75f,1},7};
    Recorder draw;
    ASSERT_TRUE(draw.BeginFrame(0, {100,50}));
    EXPECT_FALSE(draw.Text2D({}, ""));
    EXPECT_FALSE(draw.Text2D({}, std::string(1025, 'a')));
    EXPECT_FALSE(draw.Text2D({}, "bad", {}, 0));
    // U+011F, U+1F310 (missing glyph), CRLF, then an invalid UTF-8 byte.
    ASSERT_TRUE(draw.Text2D({10,5}, "\xc4\x9f\xf0\x9f\x8c\x90\r\n\xff"));
    const auto frame = draw.Seal();
    ASSERT_TRUE(frame);
    Batches batches;
    batches.Build(*frame, Math::Mat4::Identity(), 200, 100, &font);
    const auto& v = batches.text.screen;
    ASSERT_EQ(v.size(), 18u);
    EXPECT_EQ(batches.dropped, 3u);
    EXPECT_FLOAT_EQ(v[0].uv.x, .25f);
    EXPECT_FLOAT_EQ(v[6].uv.x, .5f);
    EXPECT_NEAR(v[6].vertex.x, -.62f, 1.e-6f);
    EXPECT_NEAR(v[12].vertex.y, .16f, 1.e-6f);
    batches.Build(*frame, Math::Mat4::Identity(), 200, 100);
    EXPECT_TRUE(v.empty());
    EXPECT_EQ(batches.dropped, 4u);
}

TEST(DebugDrawBatch, WorldTextClipsBehindCameraAndKeepsItsApparentSize)
{
    Font font;
    font.lineHeight = 16;
    font.glyphs[U'A'] = {{0,0},{8,16},{0,0},{1,1},8};
    Recorder draw;
    ASSERT_TRUE(draw.BeginFrame(0));
    for (float z : {-1.f,-4.f,1.f,-.05f,-30.f})
        ASSERT_TRUE(draw.Text3D({0,0,z}, "A", {.depth = Depth::XRay}, 16, {5,0}));
    const auto frame = draw.Seal();
    ASSERT_TRUE(frame);
    const auto vp = Math::Mat4::PerspectiveRH_ZO(1, 2, .1f, 20);
    Batches batches;
    batches.Build(*frame, vp, 200, 100, &font);
    const auto& v = batches.text.tested;
    ASSERT_EQ(v.size(), 12u);
    ASSERT_EQ(batches.text.hidden.size(), 12u);
    EXPECT_NEAR(v[0].vertex.x, .05f, 1.e-6f);
    EXPECT_NEAR(v[1].vertex.x, v[7].vertex.x, 1.e-6f);
    EXPECT_LT(v[0].vertex.z, v[6].vertex.z);
    EXPECT_FLOAT_EQ(batches.text.hidden[0].vertex.color.a, .22f);
    EXPECT_EQ(batches.text.Build(*frame, vp, {200,100}, &font, 11), 2u);
    EXPECT_TRUE(v.empty());
    EXPECT_TRUE(batches.text.hidden.empty());
}
} // namespace SagaEngine::DebugDraw
