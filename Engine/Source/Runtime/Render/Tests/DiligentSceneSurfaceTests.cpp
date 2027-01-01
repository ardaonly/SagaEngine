// SPDX-License-Identifier: MPL-2.0
/// @file DiligentSceneSurfaceTests.cpp
/// @brief What a draw's own surface does to its material's, without a GPU.

#include "SagaEngine/Render/Backend/Diligent/DiligentRenderBackendPrivate.h"
#include "SagaEngine/Render/Backend/Diligent/DiligentScenePasses.h"

#include <gtest/gtest.h>

#include <vector>

using namespace SagaEngine::Render;
using namespace SagaEngine::Render::Backend;

namespace
{
struct Draws
{
    MeshGPU mesh;
    MaterialGPU material;
    std::vector<Scene::DrawItem> items;
    std::vector<DrawRecord> records;

    explicit Draws(const std::size_t count) : items(count), records(count)
    {
        material.shadingModel = OpaqueShadingModel::LitPBR;
        material.metallic = 0.2f;
        material.roughness = 0.6f;
        material.emissive = {1.0f, 0.5f, 0.0f, 2.0f};
        for (std::size_t index = 0; index < count; ++index)
        {
            records[index].item = &items[index];
            records[index].mesh = &mesh;
            records[index].material = &material;
        }
    }
};
} // namespace

TEST(DiligentSceneSurface, OnlyWhatIsAskedForTakesTheMaterialsPlace)
{
    Draws draws(1);
    const auto plain = SceneObjectConstants(draws.records[0], false);
    EXPECT_FLOAT_EQ(plain.emissive.x, 2.0f);

    Scene::SurfaceOverride surface;
    draws.items[0].surface = &surface;
    const auto untouched = SceneObjectConstants(draws.records[0], false);
    EXPECT_FLOAT_EQ(untouched.emissive.x, plain.emissive.x);
    EXPECT_FLOAT_EQ(untouched.material.y, plain.material.y);

    surface.emissive[2] = 4.0f;
    surface.emissiveShare = 0.5f;
    surface.metallic = 1.0f;
    surface.metallicShare = 1.0f;
    surface.clearCoat = 0.8f;
    surface.clearCoatShare = 1.0f;
    const auto changed = SceneObjectConstants(draws.records[0], false);
    EXPECT_FLOAT_EQ(changed.emissive.x, 1.0f);
    EXPECT_FLOAT_EQ(changed.emissive.z, 2.0f);
    EXPECT_FLOAT_EQ(changed.material.x, 1.0f);
    EXPECT_FLOAT_EQ(changed.material.y, 0.6f);
    EXPECT_FLOAT_EQ(changed.clearCoat.x, 0.8f);
    EXPECT_FLOAT_EQ(changed.clearCoat.y, plain.clearCoat.y);
}

TEST(DiligentSceneSurface, OneCallDrawsOnlyEqualSurfaces)
{
    Draws draws(5);
    Scene::SurfaceOverride red;
    red.emissive[0] = 4.0f;
    red.emissiveShare = 1.0f;
    const Scene::SurfaceOverride alsoRed = red;
    draws.items[2].surface = &red;
    draws.items[3].surface = &alsoRed;
    EXPECT_EQ(SceneBatchLength(draws.records, 0, true), 2u);
    EXPECT_EQ(SceneBatchLength(draws.records, 2, true), 2u);
    EXPECT_EQ(SceneBatchLength(draws.records, 4, true), 1u);
    EXPECT_EQ(SceneBatchLength(draws.records, 0, false), 1u);
}
