// SPDX-License-Identifier: MPL-2.0
#include "SagaEngine/Math/HeightField.h"
#include <gtest/gtest.h>
#include <random>

namespace
{
using namespace SagaEngine::Math;

TEST(HeightField, FacesMatchTheTriangleListAndHaveUpwardNormals)
{
    const auto f = HeightField::FromHeights({-1,2,2,2,2},{0,2,4,10});
    ASSERT_TRUE(f);
    EXPECT_EQ(f->Anchor(),(Vec3d{-2,0,4}));
    EXPECT_EQ(f->CellIndices(0,0),(std::array<std::uint32_t,6>{0,2,1,1,2,3}));
    const auto a = f->Sample(-1.5,4.5), b = f->Sample(-.5,5.5), mid = f->Sample(-1,5);
    ASSERT_TRUE(a && b && mid);
    EXPECT_FLOAT_EQ(a->height,1.5f);
    EXPECT_FLOAT_EQ(b->height,6.5f);
    EXPECT_FLOAT_EQ(mid->height,3);
    EXPECT_EQ(a->triangleIndex,0u);
    EXPECT_EQ(b->triangleIndex,1u);
    EXPECT_EQ(mid->triangleIndex,0u);
    EXPECT_NEAR(a->normal.Dot(Vec3{-1,1,-2}),std::sqrt(6.f),1e-6f);
    EXPECT_NEAR(b->normal.Dot(Vec3{-3,1,-4}),std::sqrt(26.f),1e-6f);
    EXPECT_FLOAT_EQ(b->normal.Length(),1.f);
    EXPECT_FALSE(f->Sample(.01,6));
    EXPECT_FALSE(f->Sample(NAN,5));
}

TEST(HeightField, RejectsMalformedOrUnrepresentableData)
{
    const std::vector<float> values(4);
    EXPECT_FALSE(HeightField::FromHeights({0,0,2,2},{0,0,0}));
    EXPECT_FALSE(HeightField::FromHeights({0,0,2,2},{0,0,0,NAN}));
    EXPECT_FALSE(HeightField::FromHeights({0,0,2,2,0},values));
    EXPECT_FALSE(HeightField::FromHeights({0,0,2,2,1e-50},values));
    EXPECT_FALSE(HeightField::FromHeights({0,0,2,2,1e40},values));
    EXPECT_FALSE(HeightField::FromHeights({INT64_MAX,0,2,2},values));
    EXPECT_FALSE(HeightField::FromHeights({0,INT64_MIN,2,2},values));
    EXPECT_FALSE(HeightField::FromHeights({0,0,1026,2},values));
}

TEST(HeightField, HeadlessAndRenderedGenerationShareSamples)
{
    const TerrainGrid grid{-3000000000,250,19,7,.3,10,4};
    std::vector<Vec3> normals(grid.width*grid.depth);
    const auto a = HeightField::Generate({728},grid);
    const auto b = HeightField::Generate({728},grid,normals);
    ASSERT_TRUE(a && b);
    EXPECT_TRUE(std::equal(a->Heights().begin(),a->Heights().end(),b->Heights().begin()));
    for (const auto n : normals) EXPECT_NEAR(n.Length(),1.f,1e-6f);
    normals.pop_back();
    EXPECT_FALSE(HeightField::Generate({728},grid,normals));
    EXPECT_FALSE(HeightField::Generate({728},{0,0,1,1}));
}

TEST(HeightField, VerticalRaysSharedEdgesAndLimits)
{
    const auto f = HeightField::FromHeights({1024000000,-32,4,4},std::vector<float>(16,2));
    ASSERT_TRUE(f);
    for (int x = 0; x <= 3; ++x)
    for (int z = 0; z <= 3; ++z)
    {
        const auto s = f->Sample(1024000000.+x,z-32.);
        ASSERT_TRUE(s);
        const Ray3 down{{float(x),8,float(z)},{0,-3,0}};
        const auto hit = f->RaycastLocal(down,2);
        ASSERT_TRUE(hit);
        EXPECT_EQ(hit->t,2);
        EXPECT_EQ(hit->normal,s->normal);
        EXPECT_FALSE(f->RaycastLocal(down,1.999f));
    }
    EXPECT_TRUE(f->RaycastLocal({{1,2,1},{0,1,0}},0));
    EXPECT_TRUE(f->RaycastLocal({{4,0,4},{-1,1,-1}}));
    EXPECT_TRUE(f->RaycastLocal({{-1,4,-1},{1,-1,1}}));
    EXPECT_FALSE(f->RaycastLocal({{1,3,1},{0,0,0}}));
    EXPECT_FALSE(f->RaycastLocal({{1,3,1},{NAN,-1,0}}));
    EXPECT_FALSE(f->RaycastLocal({{1,3,1},{0,-1,0}},NAN));
    EXPECT_FALSE(f->RaycastLocal({{-1,3,1},{0,-1,0}}));
    EXPECT_FALSE(f->RaycastLocal({{1,3,1},{1,0,0}}));
}

TEST(HeightField, TraversalMatchesExhaustiveTriangleSearch)
{
    std::mt19937 random(78123);
    const auto value = [&]() { return float(random()%20001)/10000.f-1.f; };
    std::vector<float> heights(13*9);
    for (auto& h : heights) h = 3*value();
    const auto f = HeightField::FromHeights({-111,222,13,9,.7},heights);
    ASSERT_TRUE(f);
    int hits = 0;
    for (int n = 0; n < 4000; ++n)
    {
        Ray3 ray{{4+8*value(),6*value(),3+6*value()},{value(),value(),value()}};
        if (n%4 == 0) ray.direction.x = 0;
        if (n%5 == 0) ray.direction.z = 0;
        const float limit = n%3 == 0 ? 2.f : 100.f;
        std::optional<float> best;
        for (std::size_t z = 0; z+1 < f->Depth(); ++z)
        for (std::size_t x = 0; x+1 < f->Width(); ++x)
        {
            const auto a = f->Vertex(x,z), b = f->Vertex(x,z+1);
            const auto c = f->Vertex(x+1,z), d = f->Vertex(x+1,z+1);
            for (const auto& tri : {Triangle3{a,b,c},Triangle3{c,b,d}})
                if (const auto hit = IntersectTriangle(ray,tri);
                    hit && hit->t <= limit && (!best || hit->t < *best)) best = hit->t;
        }
        const auto actual = f->RaycastLocal(ray,limit);
        ASSERT_EQ(bool(actual),bool(best)) << n;
        if (!best) continue;
        ++hits;
        ASSERT_EQ(actual->t,*best) << n;
        ASSERT_TRUE(f->RaycastLocal(ray,actual->t)) << n;
        EXPECT_GT(actual->normal.y,0);
        EXPECT_NEAR(actual->normal.Length(),1.f,1e-6f);
    }
    EXPECT_GT(hits,300);
}

TEST(HeightField, SweepChecksBothFacesAndStopsAtAnInteriorRidge)
{
    const auto f = HeightField::FromHeights({0,0,2,2},{0,0,0,4});
    ASSERT_TRUE(f);
    const auto hit = f->SweepUphill({0,0,0},{1,0,1},.7f);
    ASSERT_TRUE(hit);
    EXPECT_EQ(hit->fraction,.5);
    EXPECT_EQ(hit->triangleIndex,1u);
    EXPECT_FALSE(f->SweepUphill({1,4,1},{0,0,0},.7f));
    EXPECT_FALSE(f->SweepUphill({1,0,0},{0,0,1},.7f));
    EXPECT_FALSE(f->SweepUphill({0,5,0},{1,5,1},.7f));
    EXPECT_FALSE(f->SweepUphill({0,0,0},{1,0,1},NAN));
    EXPECT_FALSE(f->SweepUphill({0,0,0},{2,0,1},.7f));
    const auto mid = f->SweepUphill({0,2,0},{1,2,1},.7f);
    ASSERT_TRUE(mid);
    EXPECT_EQ(mid->fraction,.75);
}

TEST(HeightField, SweepUsesTheApproachSideAtGridEdgesAndDistantOrigins)
{
    const auto f = HeightField::FromHeights({1024000000,-12,5,2},{0,0,4,0,0,0,0,4,0,0});
    ASSERT_TRUE(f);
    const Vec3d a{1024000000.,0,-11.5}, b{1024000004.,0,-11.5};
    const auto east = f->SweepUphill(a,b,.7f);
    const auto west = f->SweepUphill(b,a,.7f);
    ASSERT_TRUE(east && west);
    EXPECT_EQ(east->fraction,.25);
    EXPECT_EQ(west->fraction,.25);
    EXPECT_LT(east->normal.x,0);
    EXPECT_GT(west->normal.x,0);
    EXPECT_FALSE(f->SweepUphill(a,{a.x+1,0,a.z},.7f));
    const auto atEdge = f->SweepUphill({a.x+1,0,a.z},b,.7f);
    ASSERT_TRUE(atEdge);
    EXPECT_EQ(atEdge->fraction,0);
}
} // namespace
