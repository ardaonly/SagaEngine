// SPDX-License-Identifier: MPL-2.0
#include "SagaEngine/Math/TriangleBvh.h"
#include <gtest/gtest.h>
#include <limits>

namespace SagaEngine::Math
{
namespace
{
struct Mesh
{
    std::vector<Vec3> positions;
    std::vector<std::uint32_t> indices;

    void Add(Vec3 a, Vec3 b, Vec3 c)
    {
        const auto i = static_cast<std::uint32_t>(positions.size());
        positions.insert(positions.end(), {a, b, c});
        indices.insert(indices.end(), {i, i + 1, i + 2});
    }
};

TEST(TriangleBvhTests, FiniteWorldRaySurvivesLocalDirectionOverflow)
{
    const TriangleBvh mesh({{-1,-1,0},{1,-1,0},{0,1,0}}, {0,1,2});
    Transform model;
    model.position.z = 2.f;
    model.scale.z = 1.e-30f;
    const Ray3 ray{{},{0,0,1.e10f}};
    const auto hit = mesh.IntersectTransformed(ray, model);
    ASSERT_TRUE(hit);
    EXPECT_FLOAT_EQ(hit->t, 2.e-10f);
    EXPECT_FALSE(mesh.IntersectTransformed(ray, model, 0, 1.e-10f));
}

TEST(TriangleBvhTests, InvalidInputDoesNotRenumberSurvivingTriangles)
{
    const Ray3 ray{{0.25f, 0.25f, 2}, Vec3::Forward()};
    EXPECT_FALSE(TriangleBvh({}, {}).Intersect(ray));
    EXPECT_FALSE(TriangleBvh({}, {0, 1, 2}).Intersect(ray));
    const float nan = std::numeric_limits<float>::quiet_NaN();
    const TriangleBvh tree({{}, Vec3::Right(), Vec3::Up(), {nan, 0, 1}},
                           {99, 1, 2, 3, 1, 2, 0, 0, 0, 0, 1, 2, 2, 1});
    const auto hit = tree.Intersect(ray);
    ASSERT_TRUE(hit);
    EXPECT_EQ(hit->triangleIndex, 3u);
    EXPECT_EQ(hit->weights, Vec3(0.5f, 0.25f, 0.25f));
    EXPECT_FALSE(tree.Intersect({{}, {}}));
    EXPECT_FALSE(tree.Intersect({ray.origin, {nan, 0, -1}}));
    EXPECT_FALSE(tree.Intersect({{0, nan, 0}, ray.direction}));
    EXPECT_FALSE(tree.Intersect(ray, 3, 2));
    EXPECT_FALSE(tree.Intersect(ray, nan, 3));
    EXPECT_FALSE(tree.Intersect(ray, 0, nan));
}

TEST(TriangleBvhTests, SharedEdgeChoosesOriginalIndexAcrossLeaves)
{
    Mesh mesh;
    // Triangle 1 is reached first in the left child. Both contain the edge.
    mesh.Add({}, Vec3::Up(), Vec3::Right());
    mesh.Add({}, Vec3::Up(), Vec3::Left());
    for (int i = 2; i <= 8; ++i)
    {
        for (const float x : {float(i), float(-i)})
            mesh.Add({x, 0, 0}, {x, 1, 0}, {x + 0.5f, 0, 0});
    }
    const TriangleBvh tree(mesh.positions, mesh.indices);
    for (float side : {-1.f, 1.f})
    {
        const auto hit = tree.Intersect({{0, 0.25f, side}, {0, 0, -side}}, 1, 1);
        ASSERT_TRUE(hit);
        EXPECT_EQ(hit->triangleIndex, 0u);
        EXPECT_EQ(hit->weights, Vec3(0.75f, 0.25f, 0));
    }
}

TEST(TriangleBvhTests, CoincidentCentresAndPartialLastLeaf)
{
    Mesh mesh;
    for (int i = 0; i < 513; ++i) mesh.Add({}, Vec3::Right(), Vec3::Up());
    const TriangleBvh tree(mesh.positions, mesh.indices);
    const auto hit = tree.Intersect({{0.25f, 0.25f, 0}, Vec3::Back()}, 0, 0);
    ASSERT_TRUE(hit);
    EXPECT_EQ(hit->triangleIndex, 0u);
    EXPECT_EQ(hit->t, 0);
}

TEST(TriangleBvhTests, ClippingKeepsFirstInRangeOnBothSides)
{
    Mesh mesh;
    for (int i = 0; i < 33; ++i)
    {
        const float z = float(i);
        mesh.Add({0, 0, z}, {1, 0, z}, {0, 1, z});
    }
    const TriangleBvh tree(mesh.positions, mesh.indices);
    const Ray3 down{{0.25f, 0.25f, 40}, {0, 0, -2}};
    const auto top = tree.Intersect(down);
    ASSERT_TRUE(top);
    EXPECT_EQ(top->triangleIndex, 32u);
    EXPECT_EQ(top->t, 4.f);
    EXPECT_FALSE(tree.Intersect(down, 0, 3.99f));
    const auto middle = tree.Intersect(down, 12, 12);
    ASSERT_TRUE(middle);
    EXPECT_EQ(middle->triangleIndex, 16u);
    const auto up = tree.Intersect({{0.25f, 0.25f, 15.5f}, Vec3::Back()});
    ASSERT_TRUE(up);
    EXPECT_EQ(up->triangleIndex, 16u);
    EXPECT_EQ(up->t, 0.5f);
}

TEST(TriangleBvhTests, BoxAndTriangleAgreeAtRoundedFarLimit)
{
    const Vec3 a{0, 0, -0.2f}, b{1, 0, -0.2f}, c{0, 1, -0.2f};
    const Ray3 ray{{0.25f, 0.25f, 0.1f}, {0, 0, -0.7f}};
    const auto direct = IntersectTriangle(ray, {a, b, c});
    ASSERT_TRUE(direct);
    const TriangleBvh tree({a, b, c}, {0, 1, 2});
    EXPECT_TRUE(tree.Intersect(ray, direct->t, direct->t));
}

TEST(TriangleBvhTests, GridMatchesDirectScanIncludingWeights)
{
    Mesh mesh;
    for (int i = 0; i < 100; ++i)
    {
        const float x = float(i % 10), y = float(i / 10), z = float(i % 5);
        const Vec3 a{x, y, z}, b{x + 1, y, z}, c{x + 1, y + 1, z + 1}, d{x, y + 1, z};
        mesh.Add(a, b, c);
        mesh.Add(a, c, d);
    }
    const TriangleBvh tree(mesh.positions, mesh.indices);
    for (int i = 0; i < 512; ++i)
    {
        const Ray3 ray{{float(i % 23) / 2, float(i / 23) / 2, 10},
                       {i % 2 ? 0.125f : 0.f, i % 3 ? 0.f : -0.25f, -1}};
        const float minT = i % 7 == 0 ? 8.f : 0.f;
        std::optional<MeshRayHit> expected;
        for (std::size_t j = 0; j < mesh.positions.size(); j += 3)
        {
            const auto& p = mesh.positions;
            const auto hit = IntersectTriangle(ray, {p[j], p[j + 1], p[j + 2]});
            if (hit && hit->t >= minT && (!expected || hit->t < expected->t))
                expected = MeshRayHit{j / 3, hit->t, hit->weights};
        }
        const auto actual = tree.Intersect(ray, minT);
        ASSERT_EQ(bool(actual), bool(expected)) << i;
        if (!expected) continue;
        EXPECT_EQ(actual->triangleIndex, expected->triangleIndex);
        EXPECT_EQ(actual->t, expected->t);
        EXPECT_EQ(actual->weights, expected->weights);
    }
}
} // namespace
} // namespace SagaEngine::Math
