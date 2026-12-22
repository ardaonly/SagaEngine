// SPDX-License-Identifier: MPL-2.0
#include <gtest/gtest.h>

#include <SagaEngine/Render/Materials/MeshLodGenerator.h>
#include <algorithm>
#include <cmath>
#include <cstdint>

using SagaEngine::Render::GenerateMeshLods;
using SagaEngine::Render::MeshAsset;
using SagaEngine::Render::MeshLodGeneration;
using SagaEngine::Render::MeshVertex;

namespace
{

/// A welded sphere of radius 1: `around` segments round and `down` from
/// pole to pole, so it has 2 * around * (down - 1) triangles.
[[nodiscard]] MeshAsset Sphere(std::uint32_t around, std::uint32_t down)
{
    constexpr float kPi = 3.14159265f;
    MeshAsset asset{};
    asset.debugName = "LodSphere";
    asset.lodCount = 1;
    auto& lod = asset.lods[0];
    const auto vertex = [](float x, float y, float z) {
        MeshVertex v{};
        v.position = {x, y, z};
        v.normal = {x, y, z};
        return v;
    };
    lod.vertices.push_back(vertex(0.0f, 1.0f, 0.0f));
    for (std::uint32_t ring = 1; ring < down; ++ring)
    {
        const float theta = kPi * static_cast<float>(ring) / static_cast<float>(down);
        for (std::uint32_t step = 0; step < around; ++step)
        {
            const float phi = 2.0f * kPi * static_cast<float>(step) / static_cast<float>(around);
            lod.vertices.push_back(vertex(
                std::sin(theta) * std::cos(phi), std::cos(theta), std::sin(theta) * std::sin(phi)));
        }
    }
    lod.vertices.push_back(vertex(0.0f, -1.0f, 0.0f));
    const auto bottom = static_cast<std::uint32_t>(lod.vertices.size() - 1u);
    const auto at = [around](std::uint32_t ring, std::uint32_t step) {
        return 1u + (ring - 1u) * around + step % around;
    };
    for (std::uint32_t step = 0; step < around; ++step)
    {
        lod.indices.insert(lod.indices.end(), {0u, at(1, step + 1), at(1, step)});
        lod.indices.insert(lod.indices.end(), {bottom, at(down - 1, step), at(down - 1, step + 1)});
    }
    for (std::uint32_t ring = 1; ring + 1 < down; ++ring)
    {
        for (std::uint32_t step = 0; step < around; ++step)
        {
            const auto a = at(ring, step);
            const auto b = at(ring, step + 1);
            const auto c = at(ring + 1, step);
            const auto d = at(ring + 1, step + 1);
            lod.indices.insert(lod.indices.end(), {a, b, d, a, d, c});
        }
    }
    lod.submeshes.push_back({0u, static_cast<std::uint32_t>(lod.indices.size()), 7u, "Sphere"});
    return asset;
}

} // namespace

TEST(MeshLodGenerator, MakesCoarserLevelsThatStartFurtherOut)
{
    auto asset = Sphere(64, 32);
    const std::size_t triangles = asset.lods[0].indices.size() / 3u;
    ASSERT_EQ(triangles, 2u * 64u * 31u);
    ASSERT_EQ(GenerateMeshLods(asset), 4u);
    ASSERT_EQ(asset.lodCount, 4u);
    EXPECT_FLOAT_EQ(asset.lods[0].screenDistanceThreshold, 0.0f);

    std::size_t previousTriangles = triangles;
    float previousDistance = 0.0f;
    for (std::uint8_t level = 1; level < asset.lodCount; ++level)
    {
        SCOPED_TRACE(static_cast<int>(level));
        const auto& lod = asset.lods[level];
        ASSERT_FALSE(lod.indices.empty());
        ASSERT_EQ(lod.indices.size() % 3u, 0u);
        const std::size_t count = lod.indices.size() / 3u;
        // About half the triangles of the level before, and further out.
        EXPECT_LE(count, previousTriangles * 3u / 4u);
        EXPECT_GE(count, triangles / 16u);
        EXPECT_GT(lod.screenDistanceThreshold, previousDistance);
        // Only the vertices it uses, all of them still on the sphere.
        EXPECT_LT(lod.vertices.size(), asset.lods[level - 1u].vertices.size());
        for (const auto index : lod.indices)
            ASSERT_LT(index, lod.vertices.size());
        for (const auto& vertex : lod.vertices)
        {
            const auto& p = vertex.position;
            EXPECT_NEAR(std::sqrt(p.x * p.x + p.y * p.y + p.z * p.z), 1.0f, 1.0e-5f);
        }
        EXPECT_EQ(lod.vertexCountHint, lod.vertices.size());
        EXPECT_EQ(lod.indexCountHint, lod.indices.size());
        ASSERT_EQ(lod.submeshes.size(), 1u);
        EXPECT_EQ(lod.submeshes[0].indexCount, lod.indices.size());
        EXPECT_EQ(lod.submeshes[0].materialId, 7u);
        previousTriangles = count;
        previousDistance = lod.screenDistanceThreshold;
    }
    // A sphere of radius 1 halved to about 2,000 triangles still looks round
    // from a few metres; the first coarser level is not meant for arm's
    // length, and the last is meant for well beyond it.
    EXPECT_GT(asset.lods[1].screenDistanceThreshold, 1.0f);
    EXPECT_LT(asset.lods[1].screenDistanceThreshold, 100.0f);
    EXPECT_GT(asset.lods[3].screenDistanceThreshold, 2.0f * asset.lods[1].screenDistanceThreshold);
}

TEST(MeshLodGenerator, AHigherPixelErrorBringsTheLevelsCloser)
{
    auto sharp = Sphere(64, 32);
    auto loose = Sphere(64, 32);
    MeshLodGeneration settings;
    settings.pixelError = 4.0f;
    ASSERT_EQ(GenerateMeshLods(sharp), GenerateMeshLods(loose, settings));
    EXPECT_NEAR(loose.lods[1].screenDistanceThreshold,
                sharp.lods[1].screenDistanceThreshold / 4.0f,
                sharp.lods[1].screenDistanceThreshold * 0.01f);
}

TEST(MeshLodGenerator, LeavesMeshesItCannotOrNeedNotSimplify)
{
    // Too few triangles.
    auto small = Sphere(8, 6);
    ASSERT_LT(small.lods[0].indices.size() / 3u, MeshLodGeneration{}.minimumTriangles);
    EXPECT_EQ(GenerateMeshLods(small), 1u);
    EXPECT_TRUE(small.lods[1].indices.empty());

    // Levels already given, more than one submesh, or not a triangle list.
    auto given = Sphere(64, 32);
    given.lodCount = 2;
    EXPECT_EQ(GenerateMeshLods(given), 2u);
    EXPECT_TRUE(given.lods[1].indices.empty());

    auto split = Sphere(64, 32);
    split.lods[0].submeshes.push_back(split.lods[0].submeshes[0]);
    EXPECT_EQ(GenerateMeshLods(split), 1u);

    auto ragged = Sphere(64, 32);
    ragged.lods[0].indices.pop_back();
    EXPECT_EQ(GenerateMeshLods(ragged), 1u);

    auto broken = Sphere(64, 32);
    broken.lods[0].indices[5] = 1000000u;
    EXPECT_EQ(GenerateMeshLods(broken), 1u);

    // A flat grid loses no shape however far it is simplified, so its
    // levels start almost at once, still in order.
    MeshAsset grid{};
    grid.lodCount = 1;
    auto& lod = grid.lods[0];
    constexpr std::uint32_t kSide = 24;
    for (std::uint32_t y = 0; y <= kSide; ++y)
        for (std::uint32_t x = 0; x <= kSide; ++x)
        {
            MeshVertex v{};
            v.position = {static_cast<float>(x), 0.0f, static_cast<float>(y)};
            lod.vertices.push_back(v);
        }
    for (std::uint32_t y = 0; y < kSide; ++y)
        for (std::uint32_t x = 0; x < kSide; ++x)
        {
            const std::uint32_t a = y * (kSide + 1) + x;
            lod.indices.insert(lod.indices.end(),
                               {a, a + kSide + 1, a + 1, a + 1, a + kSide + 1, a + kSide + 2});
        }
    ASSERT_GT(GenerateMeshLods(grid), 1u);
    float previous = 0.0f;
    for (std::uint8_t level = 1; level < grid.lodCount; ++level)
    {
        EXPECT_GT(grid.lods[level].screenDistanceThreshold, previous);
        previous = grid.lods[level].screenDistanceThreshold;
    }
}
