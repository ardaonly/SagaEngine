// SPDX-License-Identifier: MPL-2.0
#include "SagaEngine/Math/Geometry3.h"
#include <gtest/gtest.h>
#include <limits>

namespace SagaEngine::Math
{
namespace
{
constexpr Capsule3 kCapsule{{{0, -1, 0}, {0, 1, 0}}, 0.5f};

TEST(RoundShapes, ThinCapsuleIncludesBothEndsInEitherOrder)
{
    for (float length : {1.e4f, 1.e20f})
    {
        const Vec3 a{length,0,0}, b{.0001f,0,0};
        for (auto spine : {Segment3{a,b}, Segment3{b,a}})
        {
            const Capsule3 c{spine,.00005f};
            EXPECT_TRUE(c.Contains(a));
            EXPECT_TRUE(c.Contains(b));
            EXPECT_EQ(c.SignedDistance(b), -c.radius);
            EXPECT_EQ(spine.ClosestPoint({.001f,1,0}), Vec3(.001f,0,0));
        }
    }
}

TEST(RoundShapes, LongCapsuleKeepsSmallEndAndClipsTheCylinderInBothOrders)
{
    const Vec3 a{1.e20f,0,0}, b{1,0,0};
    for (auto spine : {Segment3{a,b}, Segment3{b,a}})
    {
        const Capsule3 shape{spine,.25f};
        const auto cap = IntersectCapsule({{},Vec3::Right()}, shape);
        ASSERT_TRUE(cap);
        EXPECT_FLOAT_EQ(cap->t, .75f);
        EXPECT_FLOAT_EQ(cap->point.x, .75f);
        EXPECT_EQ(cap->normal, -Vec3::Right());
        EXPECT_FALSE(IntersectCapsule({{0,1,0},{0,-1,0}}, shape));
        const auto side = IntersectCapsule({{2,1,0},{0,-1,0}}, shape);
        ASSERT_TRUE(side);
        EXPECT_EQ(side->point, Vec3(2,.25f,0));
    }
}

TEST(RoundShapes, ReportedParameterCanBeReusedAsInclusiveLimit)
{
    const Ray3 r{{-2,0,0},{25,0,0}};
    const Sphere3 s{{},1};
    const Capsule3 c{{{0,-1,0},{0,1,0}},1};
    const auto hit = IntersectSphere(r,s);
    ASSERT_TRUE(hit);
    EXPECT_TRUE(IntersectSphere(r,s,hit->t));
    EXPECT_TRUE(IntersectCapsule(r,c,hit->t));
    EXPECT_FALSE(IntersectSphere(r,s,std::nextafter(hit->t,0.f)));
    EXPECT_FALSE(IntersectCapsule(r,c,std::nextafter(hit->t,0.f)));
}

TEST(RoundShapes, SolidQueriesUseTheNearestPartOfTheSpine)
{
    const Sphere3 sphere{{1, 0, 0}, 2};
    EXPECT_EQ(sphere.Bounds().min, Vec3(-1, -2, -2));
    EXPECT_EQ(sphere.SignedDistance(sphere.centre), -2);
    EXPECT_EQ(sphere.ClosestPoint({5, 0, 0}), Vec3(3, 0, 0));
    EXPECT_TRUE(sphere.Contains({3, 0, 0}));
    EXPECT_EQ(kCapsule.Bounds().max, Vec3(0.5f, 1.5f, 0.5f));
    EXPECT_EQ(kCapsule.Bounds().min, Vec3(-0.5f, -1.5f, -0.5f));
    EXPECT_EQ(kCapsule.ClosestPoint({0.25f, 0, 0}), Vec3(0.25f, 0, 0));
    EXPECT_EQ(kCapsule.ClosestPoint({2, 0.5f, 0}), Vec3(0.5f, 0.5f, 0));
    EXPECT_EQ(kCapsule.ClosestPoint({0, -3, 0}), Vec3(0, -1.5f, 0));
    EXPECT_EQ(kCapsule.SignedDistance({0, 2, 0}), 0.5f);
    EXPECT_TRUE(kCapsule.Contains({0, 1.5f, 0}));
    EXPECT_FALSE(kCapsule.Contains({0.5f, 1.1f, 0}));
}

TEST(RoundShapes, RayParameterScalesWithDirectionAndMaxTIsInclusive)
{
    const Ray3 ray{{0, 0, 3}, {0, 0, -2}};
    const Sphere3 sphere{{}, 0.5f};
    EXPECT_FALSE(IntersectSphere(ray, sphere, 1.24f));
    EXPECT_FALSE(IntersectCapsule(ray, kCapsule, 1.24f));
    for (const auto& hit : {IntersectSphere(ray, sphere, 1.25f), IntersectCapsule(ray, kCapsule, 1.25f)})
    {
        ASSERT_TRUE(hit);
        EXPECT_EQ(hit->t, 1.25f);
        EXPECT_EQ(hit->point, Vec3(0, 0, 0.5f));
        EXPECT_EQ(hit->normal, Vec3::Back());
    }
}

TEST(RoundShapes, AxialRayExitsOnlyThroughExposedCaps)
{
    for (Vec3 direction : {Vec3::Up(), Vec3::Down()})
    {
        const auto hit = IntersectCapsule({{}, direction}, kCapsule);
        ASSERT_TRUE(hit);
        EXPECT_EQ(hit->t, 1.5f);
        EXPECT_EQ(hit->normal, direction);
        EXPECT_FALSE(IntersectCapsule({{}, direction}, kCapsule, 1.4f));
        EXPECT_FALSE(IntersectCapsule({direction * 3, direction}, kCapsule));
    }
    const auto insideCap = IntersectCapsule({{0, 1.25f, 0}, Vec3::Down()}, kCapsule);
    ASSERT_TRUE(insideCap);
    EXPECT_EQ(insideCap->t, 2.75f);
    EXPECT_EQ(insideCap->normal, Vec3::Down());
}

TEST(RoundShapes, TangencyAndSurfaceStartsIncludeTheSeams)
{
    for (float y : {-1.f, 0.f, 1.f})
    {
        const auto tangent = IntersectCapsule({{0.5f, y, 3}, Vec3::Forward()}, kCapsule);
        ASSERT_TRUE(tangent);
        EXPECT_EQ(tangent->t, 3);
        EXPECT_EQ(tangent->normal, Vec3::Right());
        EXPECT_FALSE(IntersectCapsule({{0.50001f, y, 3}, Vec3::Forward()}, kCapsule));
        for (Vec3 d : {Vec3::Right(), Vec3::Left(), Vec3::Up(), Vec3::Forward()})
        {
            const auto hit = IntersectCapsule({{0.5f, y, 0}, d}, kCapsule, 0);
            ASSERT_TRUE(hit);
            EXPECT_EQ(hit->t, 0);
            EXPECT_EQ(hit->normal, Vec3::Right());
        }
    }
}

TEST(RoundShapes, ObliqueCapsuleWorksInBothEndpointOrders)
{
    const Vec3 a{1, 2, 3}, b{3, 4, 3};
    for (Segment3 spine : {Segment3{a, b}, Segment3{b, a}})
    {
        const Capsule3 shape{spine, 1};
        const auto side = IntersectCapsule({{2, 3, 7}, Vec3::Forward()}, shape);
        ASSERT_TRUE(side);
        EXPECT_EQ(side->t, 3);
        EXPECT_EQ(side->normal, Vec3::Back());
        const auto cap = IntersectCapsule({{5, 6, 3}, {-1, -1, 0}}, shape);
        ASSERT_TRUE(cap);
        EXPECT_NEAR(cap->t, 2 - std::sqrt(0.5), 1e-6);
        EXPECT_LT(cap->normal.DistanceTo(Vec3(1, 1, 0).Normalized()), 1e-6f);
    }
}

TEST(RoundShapes, ZeroLengthSpineMatchesSphere)
{
    const Vec3 c{2, 3, 4};
    const Capsule3 shape{{c, c}, 1};
    for (Ray3 ray : {Ray3{c, Vec3::Up()}, Ray3{{5, 3, 4}, Vec3::Left()},
                     Ray3{{5, 3, 4}, Vec3::Right()}, Ray3{{2, 3, 5}, Vec3::Forward()}})
    {
        const auto a = IntersectSphere(ray, {c, 1});
        const auto b = IntersectCapsule(ray, shape);
        ASSERT_EQ(bool(a), bool(b));
        if (!a) continue;
        EXPECT_EQ(a->t, b->t);
        EXPECT_EQ(a->normal, b->normal);
        EXPECT_EQ(a->point, b->point);
    }
}

TEST(RoundShapes, ExtremeDirectionScalesAndDistantGrazingRay)
{
    for (float speed : {1e-25f, 1e25f})
    {
        const auto hit = IntersectCapsule({{3, 0, 0}, {-speed, 0, 0}}, kCapsule);
        ASSERT_TRUE(hit);
        EXPECT_NEAR(hit->t * speed, 2.5f, 1e-6f);
        EXPECT_EQ(hit->normal, Vec3::Right());
    }
    const Ray3 miss{{0.5001f, 0, 1e7f}, Vec3::Forward()};
    EXPECT_FALSE(IntersectCapsule(miss, kCapsule));
    EXPECT_FALSE(IntersectUnitRaySphere(miss, {}, 0.5f));
}

TEST(RoundShapes, DistantHitPreservesPointAndNormalEvenWhenTRoundsToCentre)
{
    const auto cap = IntersectCapsule({{0, 1e25f, 0}, Vec3::Down()}, kCapsule);
    ASSERT_TRUE(cap);
    EXPECT_EQ(cap->point, Vec3(0, 1.5f, 0));
    EXPECT_EQ(cap->normal, Vec3::Up());
    const Ray3 ray{{1e25f, 0, 0}, Vec3::Left()};
    for (const auto& hit : {IntersectCapsule(ray, kCapsule), IntersectSphere(ray, {{}, 0.5f})})
    {
        ASSERT_TRUE(hit);
        EXPECT_EQ(hit->t, 1e25f);
        EXPECT_EQ(hit->normal, Vec3::Right());
        EXPECT_EQ(hit->point, Vec3(0.5f, 0, 0));
    }
}

TEST(RoundShapes, InvalidRaysAndShapesMiss)
{
    const float inf = std::numeric_limits<float>::infinity();
    const float nan = std::numeric_limits<float>::quiet_NaN();
    const Ray3 ray{{}, Vec3::Right()};
    for (Ray3 invalid : {Ray3{{}, {}}, Ray3{{}, {0, inf, 0}}, Ray3{{0, nan, 0}, Vec3::Up()}})
    {
        EXPECT_FALSE(IntersectCapsule(invalid, kCapsule));
        EXPECT_FALSE(IntersectSphere(invalid, {{}, 1}));
    }
    for (float radius : {0.f, -1.f, inf, nan})
    {
        EXPECT_FALSE(IntersectCapsule(ray, {kCapsule.spine, radius}));
        EXPECT_FALSE(IntersectSphere(ray, {{}, radius}));
    }
    EXPECT_FALSE(IntersectCapsule(ray, {{{inf, 0, 0}, {}}, 1}));
    EXPECT_FALSE(IntersectSphere(ray, {{nan, 0, 0}, 1}));
    EXPECT_FALSE(IntersectCapsule(ray, kCapsule, nan));
    EXPECT_FALSE(IntersectSphere(ray, {{}, 1}, -1));
}
} // namespace
} // namespace SagaEngine::Math
