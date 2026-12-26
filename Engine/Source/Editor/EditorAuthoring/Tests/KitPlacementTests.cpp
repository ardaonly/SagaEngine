// SPDX-License-Identifier: MPL-2.0

#include "SagaEditor/Gizmos/PlacementMarker.h"
#include "SagaEditor/Kit/KitItems.h"

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

#include <cmath>

namespace
{
using Json = nlohmann::json;

Json TransformOf(const std::string& components)
{
    for (const auto& component : Json::parse(components))
        if (component.value("type", std::string{}) == "Transform") return component;
    return {};
}

SagaEditor::ViewportCamera Camera()
{
    SagaEditor::ViewportCamera camera;
    camera.pivot = {0.0f, 0.0f, 0.0f};
    camera.orbitRadius = 12.0f;
    camera.pitchRadians = -0.6;
    return camera;
}
} // namespace

TEST(KitPlacementTests, APlacedPartKeepsItsHeightAboveThePointItStandsOn)
{
    const std::string door =
        R"([{"type":"Transform","position":[0,1,0],"rotation":[0,0,0,1],"scale":[1,2,0.2]},{"type":"Mesh"}])";
    const auto moved = SagaEditor::MoveKitObject(door, {{3.0f, 0.5f, -2.0f}, 0.0f, false});
    const auto transform = TransformOf(moved);
    EXPECT_FLOAT_EQ(transform["position"][0].get<float>(), 3.0f);
    EXPECT_FLOAT_EQ(transform["position"][1].get<float>(), 1.5f);
    EXPECT_FLOAT_EQ(transform["position"][2].get<float>(), -2.0f);
    EXPECT_FLOAT_EQ(transform["scale"][1].get<float>(), 2.0f);
    EXPECT_EQ(Json::parse(moved).size(), 2u);
}

TEST(KitPlacementTests, ATurnGoesAroundTheUpAxisIn3DAndTheScreenIn2D)
{
    const std::string piece = R"([{"type":"Transform","position":[0,0,0],"rotation":[0,0,0,1]}])";
    const auto flat = TransformOf(SagaEditor::MoveKitObject(piece, {{}, 90.0f, false}))["rotation"];
    EXPECT_NEAR(flat[1].get<double>(), std::sqrt(0.5), 1e-6);
    EXPECT_NEAR(flat[3].get<double>(), std::sqrt(0.5), 1e-6);
    EXPECT_NEAR(flat[2].get<double>(), 0.0, 1e-6);
    const auto screen = TransformOf(SagaEditor::MoveKitObject(piece, {{}, 90.0f, true}))["rotation"];
    EXPECT_NEAR(screen[2].get<double>(), std::sqrt(0.5), 1e-6);
    EXPECT_NEAR(screen[1].get<double>(), 0.0, 1e-6);
}

TEST(KitPlacementTests, AnObjectWithNoTransformGetsOneAtThePoint)
{
    const auto moved = SagaEditor::MoveKitObject(R"([{"type":"Light"}])", {{1.0f, 0.0f, 4.0f}, 0.0f, false});
    const auto transform = TransformOf(moved);
    ASSERT_TRUE(transform.is_object());
    EXPECT_FLOAT_EQ(transform["position"][2].get<float>(), 4.0f);
    EXPECT_EQ(SagaEditor::MoveKitObject("not json", {}), "not json");
}

TEST(KitPlacementTests, TheMarkFacesTheWayThePartWillFace)
{
    const auto ahead = SagaEditor::PlacementFacing(0.0f, false);
    EXPECT_NEAR(ahead.z, -1.0f, 1e-6f);
    const auto left = SagaEditor::PlacementFacing(90.0f, false);
    EXPECT_NEAR(left.x, -1.0f, 1e-6f);
    const auto up = SagaEditor::PlacementFacing(90.0f, true);
    EXPECT_NEAR(up.y, 1.0f, 1e-6f);
    const auto lines = SagaEditor::PlacementMarkerOverlay(Camera(), {0.0f, 0.0f, 0.0f}, 0.0f, false, 1.0f,
                                                          800.0f, 600.0f, 1.0f);
    // The square, its middle and the arrow, each with a shade under it.
    EXPECT_EQ(lines.size(), 2u * 9u);
    EXPECT_TRUE(SagaEditor::PlacementMarkerOverlay(Camera(), {}, 0.0f, false, 0.0f, 800.0f, 600.0f, 1.0f).empty());
}

TEST(KitPlacementTests, TheMarkIsAsWideAsThePart)
{
    SagaEditor::KitItem wall;
    wall.objects.push_back({"Wall", R"([{"type":"Transform","position":[0,1,0],"scale":[4,2,0.2]}])", {}});
    wall.objects.push_back({"Trim", R"([{"type":"Transform","scale":[20,20,20]}])", 0});
    EXPECT_FLOAT_EQ(SagaEditor::KitItemFootprint(wall, false), 4.0f);
    EXPECT_FLOAT_EQ(SagaEditor::KitItemFootprint(wall, true), 4.0f);
    SagaEditor::KitItem light;
    light.objects.push_back({"Light", R"([{"type":"Light"}])", {}});
    EXPECT_FLOAT_EQ(SagaEditor::KitItemFootprint(light, false), 1.0f);
}

TEST(KitPlacementTests, APartWithoutItsBehaviorKeepsOnlyItsLook)
{
    for (const auto& part : SagaEditor::SagaKitItems())
    {
        const auto plain = SagaEditor::KitItemWithoutBehavior(part);
        EXPECT_TRUE(plain.scripts.empty()) << part.key;
        EXPECT_FALSE(plain.steeredWithMove) << part.key;
        EXPECT_TRUE(plain.controls.empty()) << part.key;
        ASSERT_EQ(plain.objects.size(), part.objects.size());
        for (const auto& object : plain.objects)
        {
            bool shape = false;
            for (const auto& component : Json::parse(object.componentsJson))
            {
                EXPECT_NE(component.value("type", std::string{}), "BehaviorAttachment") << part.key;
                shape = shape || component.value("type", std::string{}) == "MeshRenderer";
            }
            if (part.objects.front().componentsJson.find("MeshRenderer") != std::string::npos)
                EXPECT_TRUE(shape) << part.key << " keeps its shape";
        }
    }
}
