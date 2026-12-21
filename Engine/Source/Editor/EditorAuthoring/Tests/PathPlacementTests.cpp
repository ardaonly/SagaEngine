// SPDX-License-Identifier: MPL-2.0
#include "SagaEditor/SceneEditing/PathPlacement.h"
#include "SagaEditor/SceneEditing/ObjectBrush.h"
#include "SagaEditor/Viewport/EditorRenderSceneSnapshot.h"
#include "SagaEditor/SceneEditing/ScatterPlacement.h"
#include "SagaEditor/Commands/UndoRedoStack.h"

#include <gtest/gtest.h>

#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <limits>
#include <set>

namespace SagaEditor
{
namespace
{
class PathPlacementTests : public ::testing::Test
{
protected:
    std::filesystem::path root = std::filesystem::temp_directory_path() /
        ("saga-path-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    std::filesystem::path path = root / "Street.sagascene";
    SceneDocument scene{path};
    UndoRedoStack history;

    void SetUp() override
    {
        std::filesystem::create_directories(root);
        std::ofstream(path) << R"({"schemaVersion":2,"sceneId":"street","entities":[
          {"entityId":"road","name":"Road","components":[
            {"type":"Transform","position":[5,0,0],"rotation":[0,0,0,1],"scale":[1,1,1]}]},
          {"entityId":"bulb","name":"Bulb","parentEntityId":"lamp","components":[
            {"type":"Transform","position":[0,3,0],"rotation":[0,0,0,1],"scale":[1,1,1]},
            {"type":"PointLight","color":[1,1,1],"intensity":4,"range":6}]},
          {"entityId":"lamp","name":"Lamp","parentEntityId":"road","components":[
            {"type":"Transform","position":[3,2,-4],"rotation":[0,0,0,1],"scale":[2,2,2]},
            {"type":"MeshRenderer","meshAssetId":"lamp.obj","materialAssetId":"metal"}]}
        ]})";
        ASSERT_TRUE(scene.Load());
    }
    void TearDown() override
    {
        (void)scene.DiscardRecovery();
        std::filesystem::remove_all(root);
    }
};

TEST_F(PathPlacementTests, CopiesPropTreeAsOneUndoableGroupAndRoundTrips)
{
    PathPlacement tool(scene, "lamp");
    const auto before = scene.Snapshot().inMemoryRevision;
    const auto layout = tool.Preview({});
    ASSERT_TRUE(layout.error.empty()) << layout.error;
    ASSERT_EQ(layout.copies.size(), 4u);
    EXPECT_EQ(scene.Snapshot().inMemoryRevision, before);
    EXPECT_FALSE(history.CanUndo());
    std::string error;
    const auto id = tool.Commit(scene, history, {}, error);
    ASSERT_TRUE(id) << error;
    ASSERT_EQ(scene.Entities().size(), 12u);
    const auto* group = scene.FindEntity(*id);
    ASSERT_TRUE(group && group->transform);
    EXPECT_EQ(group->parentEntityId, "road");
    EXPECT_EQ(group->transform->position, scene.FindEntity("lamp")->transform->position);
    std::set<std::string> ids;
    std::size_t count = 0;
    for (const auto& entity : scene.Entities())
    {
        ASSERT_TRUE(ids.insert(entity.entityId).second);
        if (entity.parentEntityId != *id) continue;
        ASSERT_TRUE(entity.transform);
        EXPECT_NEAR(entity.transform->position[0], 5.0 * static_cast<double>(++count), 0.001);
        EXPECT_EQ(entity.transform->scale[0], 2);
        ASSERT_EQ(entity.components.size(), 2u);
        EXPECT_EQ(entity.components[1].type, "MeshRenderer");
    }
    ASSERT_EQ(count, 4u);
    history.Undo();
    EXPECT_EQ(scene.Entities().size(), 3u);
    EXPECT_FALSE(history.CanUndo());
    history.Redo();
    ASSERT_EQ(scene.Entities().size(), 12u);
    ASSERT_EQ(scene.Save(), DocumentSaveStatus::Saved);
    SceneDocument reopened(path);
    ASSERT_TRUE(reopened.Load());
    ASSERT_EQ(reopened.Entities().size(), ids.size());
    for (const auto& name : ids) EXPECT_NE(reopened.FindEntity(name), nullptr);
    const auto* bulb = reopened.FindEntity("bulb-4");
    ASSERT_TRUE(bulb && bulb->transform && bulb->parentEntityId);
    EXPECT_EQ(*bulb->parentEntityId, "lamp-4");
    EXPECT_EQ(bulb->transform->position[1], 3);
    ASSERT_EQ(bulb->components.size(), 2u);
    EXPECT_EQ(bulb->components[1].type, "PointLight");
}

TEST_F(PathPlacementTests, FitAdjustsSpacingAndForwardOrientation)
{
    PathPlacement tool(scene, "lamp");
    PathSettings settings;
    settings.spacing = 7;
    auto layout = tool.Preview(settings);
    ASSERT_EQ(layout.copies.size(), 2u);
    EXPECT_NEAR(layout.copies.back().position[0], 14, 0.001);
    settings.fit = settings.follow = true;
    layout = tool.Preview(settings);
    ASSERT_EQ(layout.copies.size(), 3u);
    EXPECT_NEAR(layout.step, 20.0 / 3.0, 0.001);
    EXPECT_NEAR(layout.copies.back().position[0], 20, 0.001);
    EXPECT_NEAR(std::abs(layout.copies.front().rotation[1]), std::sqrt(0.5), 0.001);
}

TEST_F(PathPlacementTests, ClosedRouteSkipsTheAnchorAtTheSeam)
{
    PathPlacement tool(scene, "lamp");
    PathSettings settings;
    settings.offsets = {{10,0,0}, {10,0,10}, {0,0,10}};
    settings.closed = settings.fit = true;
    const auto initial = tool.Preview(settings);
    ASSERT_TRUE(initial.error.empty()) << initial.error;
    settings.spacing = initial.length / 8;
    const auto layout = tool.Preview(settings);
    ASSERT_EQ(layout.copies.size(), 7u);
    for (const auto& copy : layout.copies)
        EXPECT_GT(std::hypot(copy.position[0], copy.position[2]), 0.1);
}

TEST_F(PathPlacementTests, RejectsBadOrExcessiveRequestsWithoutEdits)
{
    PathPlacement tool(scene, "lamp");
    PathSettings settings;
    std::string error;
    for (double spacing : {0.0, -1.0, 0.001, std::numeric_limits<double>::quiet_NaN()})
    {
        settings.spacing = spacing;
        EXPECT_FALSE(tool.Commit(scene, history, settings, error));
        EXPECT_FALSE(error.empty());
    }
    settings.spacing = 1;
    settings.offsets = {{0,0,0}};
    EXPECT_FALSE(tool.Commit(scene, history, settings, error));
    settings.offsets = {{513,0,0}};
    EXPECT_FALSE(tool.Commit(scene, history, settings, error));
    EXPECT_FALSE(history.CanUndo());
    EXPECT_FALSE(scene.Snapshot().dirty);
    EXPECT_EQ(scene.Entities().size(), 3u);
}

TEST_F(PathPlacementTests, ChangedSceneCannotReceiveAnOldPreview)
{
    PathPlacement tool(scene, "lamp");
    ASSERT_TRUE(scene.RenameEntity("lamp", "Changed"));
    std::string error;
    EXPECT_FALSE(tool.Commit(scene, history, {}, error));
    EXPECT_FALSE(history.CanUndo());
    EXPECT_EQ(scene.Entities().size(), 3u);
    EXPECT_EQ(scene.FindEntity("lamp")->name, "Changed");
}

using ScatterPlacementTests = PathPlacementTests;

TEST_F(ScatterPlacementTests, SeedAndStyleAreIndependentAndPreviewDoesNotEdit)
{
    const ScatterPlacement tool(scene, "lamp");
    ScatterSettings settings;
    const auto first = tool.Preview(settings);
    ASSERT_TRUE(first.error.empty()) << first.error;
    ASSERT_EQ(first.copies.size(), settings.count);
    EXPECT_DOUBLE_EQ(first.copies.front().position[0], -3.763796570710838);
    EXPECT_DOUBLE_EQ(first.copies.front().position[2], 8.896289526019245);
    const auto repeat = tool.Preview(settings);
    ASSERT_EQ(first.copies.size(), repeat.copies.size());
    settings.minScale = settings.maxScale = 1.5;
    settings.yawDegrees = 0;
    const auto restyled = tool.Preview(settings);
    ASSERT_EQ(first.copies.size(), restyled.copies.size());
    for (std::size_t i = 0; i < settings.count; ++i)
    {
        EXPECT_EQ(first.copies[i].position, repeat.copies[i].position);
        EXPECT_EQ(first.copies[i].rotation, repeat.copies[i].rotation);
        EXPECT_EQ(first.copies[i].scale, repeat.copies[i].scale);
        EXPECT_EQ(first.copies[i].position, restyled.copies[i].position);
        EXPECT_EQ(restyled.copies[i].rotation, scene.FindEntity("lamp")->transform->rotation);
        EXPECT_DOUBLE_EQ(restyled.copies[i].scale[0], 3.0);
    }
    ++settings.seed;
    const auto changed = tool.Preview(settings);
    ASSERT_FALSE(changed.copies.empty());
    EXPECT_NE(changed.copies.front().position, first.copies.front().position);
    EXPECT_FALSE(scene.Snapshot().dirty);
    EXPECT_FALSE(history.CanUndo());
}

TEST_F(ScatterPlacementTests, ChecksBothShapesAndDistancesAcrossNegativeCellBoundaries)
{
    const ScatterPlacement tool(scene, "lamp");
    for (bool ellipse : {false, true})
    {
        ScatterSettings s;
        s.ellipse = ellipse;
        s.groves = ellipse;
        s.width = 60;
        s.depth = 40;
        s.offsetX = -9;
        s.offsetZ = 4;
        s.minDistance = 1.25;
        s.count = 60;
        const auto plan = tool.Preview(s);
        ASSERT_EQ(plan.copies.size(), s.count) << plan.error;
        for (std::size_t i = 0; i < s.count; ++i)
        {
            const auto& p = plan.copies[i].position;
            const double u = (p[0] - s.offsetX) * 2 / s.width;
            const double v = (p[2] - s.offsetZ) * 2 / s.depth;
            EXPECT_LE(std::abs(u), 1);
            EXPECT_LE(std::abs(v), 1);
            if (ellipse) { EXPECT_LE(u * u + v * v, 1.0); }
            EXPECT_EQ(p[1], 0);
            EXPECT_GE(std::hypot(p[0], p[2]), s.minDistance);
            for (std::size_t j = 0; j < i; ++j)
            {
                const auto& q = plan.copies[j].position;
                ASSERT_GE(std::hypot(p[0] - q[0], p[2] - q[2]), s.minDistance);
            }
        }
    }
}

TEST_F(ScatterPlacementTests, CrowdedAreaRequiresExplicitPartialAcceptance)
{
    const ScatterPlacement tool(scene, "lamp");
    ScatterSettings s;
    s.width = s.depth = 0.1;
    s.offsetX = 10;
    s.count = 5;
    auto plan = tool.Preview(s);
    ASSERT_EQ(plan.copies.size(), 1u);
    EXPECT_LE(plan.attempts, 256u);
    std::string error;
    EXPECT_FALSE(tool.Commit(scene, history, s, error));
    EXPECT_FALSE(history.CanUndo());
    EXPECT_FALSE(scene.Snapshot().dirty);
    s.allowFewer = true;
    ASSERT_TRUE(tool.Commit(scene, history, s, error)) << error;
    EXPECT_EQ(scene.Entities().size(), 6u);
    // The mesh now lives inside a placement group under the translated road.
    const ScatterPlacement second(scene, "lamp");
    EXPECT_TRUE(second.Preview(s).copies.empty());
    s.avoidMeshes = false;
    EXPECT_EQ(second.Preview(s).copies.size(), 1u);
    s.offsetX = 0;
    EXPECT_TRUE(second.Preview(s).copies.empty()) << "The source is always protected.";
}

TEST_F(ScatterPlacementTests, PreviewMatchesSavedGroupWithChildrenAndOneUndo)
{
    const ScatterPlacement tool(scene, "lamp");
    ScatterSettings s;
    s.count = 6;
    const auto plan = tool.Preview(s);
    ASSERT_EQ(plan.copies.size(), s.count);
    std::string error;
    const auto id = tool.Commit(scene, history, s, error);
    ASSERT_TRUE(id) << error;
    ASSERT_EQ(scene.Entities().size(), 16u);
    history.Undo();
    EXPECT_FALSE(history.CanUndo());
    EXPECT_EQ(scene.Entities().size(), 3u);
    history.Redo();
    ASSERT_EQ(scene.Save(), DocumentSaveStatus::Saved);
    SceneDocument saved(path);
    ASSERT_TRUE(saved.Load());
    const auto* group = saved.FindEntity(*id);
    ASSERT_TRUE(group && group->transform);
    EXPECT_EQ(group->parentEntityId, "road");
    EXPECT_EQ(group->transform->position, saved.FindEntity("lamp")->transform->position);
    for (std::size_t i = 0; i < s.count; ++i)
    {
        const auto suffix = std::to_string(i + 1);
        const auto* lamp = saved.FindEntity("lamp-" + suffix);
        const auto* bulb = saved.FindEntity("bulb-" + suffix);
        ASSERT_TRUE(lamp && lamp->transform && bulb && bulb->transform);
        EXPECT_EQ(lamp->parentEntityId, id);
        EXPECT_EQ(bulb->parentEntityId, lamp->entityId);
        EXPECT_EQ(bulb->transform->position[1], 3.0);
        EXPECT_EQ(lamp->transform->position, plan.copies[i].position);
        EXPECT_EQ(lamp->transform->rotation, plan.copies[i].rotation);
        EXPECT_EQ(lamp->transform->scale, plan.copies[i].scale);
    }
}

TEST_F(ScatterPlacementTests, RespectsPathMeshesAndFreesTheirSpaceAfterUndo)
{
    std::string error;
    const PathPlacement pathTool(scene, "lamp");
    ASSERT_TRUE(pathTool.Commit(scene, history, {}, error)) << error;
    ScatterSettings s;
    s.width = s.depth = 0.1;
    s.offsetX = 5;
    s.count = 1;
    const ScatterPlacement blocked(scene, "lamp");
    const auto plan = blocked.Preview(s);
    ASSERT_EQ(plan.nearby.size(), 1u);
    EXPECT_TRUE(plan.copies.empty());
    EXPECT_FALSE(blocked.Commit(scene, history, s, error));
    history.Undo();
    ASSERT_EQ(scene.Entities().size(), 3u);
    const ScatterPlacement freeArea(scene, "lamp");
    EXPECT_EQ(freeArea.Preview(s).copies.size(), 1u);
    s = {};
    s.width = s.depth = 1000;
    s.count = 512;
    EXPECT_EQ(freeArea.Preview(s).copies.size(), 512u);
    EXPECT_FALSE(history.CanUndo());
}

TEST_F(ScatterPlacementTests, InvalidOptionsAndStalePlansNeverEnterUndoHistory)
{
    const ScatterPlacement tool(scene, "lamp");
    std::string error;
    ScatterSettings s;
    s.minDistance = 0;
    EXPECT_FALSE(tool.Commit(scene, history, s, error));
    s = {};
    s.count = 513;
    EXPECT_FALSE(tool.Commit(scene, history, s, error));
    s = {};
    s.minScale = 2;
    EXPECT_FALSE(tool.Commit(scene, history, s, error));
    s = {};
    s.width = std::numeric_limits<double>::infinity();
    EXPECT_FALSE(tool.Commit(scene, history, s, error));
    ASSERT_TRUE(scene.RenameEntity("lamp", "Moved"));
    EXPECT_FALSE(tool.Commit(scene, history, {}, error));
    EXPECT_FALSE(history.CanUndo());
    EXPECT_EQ(scene.Entities().size(), 3u);
    EXPECT_EQ(scene.FindEntity("lamp")->name, "Moved");
}

TEST_F(PathPlacementTests, RefusesScriptedChildrenInsteadOfCopyingBindings)
{
    ASSERT_TRUE(scene.AddComponent("bulb",
        R"({"type":"BehaviorAttachment","attachmentId":"script","behaviorModuleId":"behavior://bulb","instanceConfiguration":{},"requiredCapabilities":[],"enabled":true})"));
    PathPlacement tool(scene, "lamp");
    EXPECT_FALSE(tool.Error().empty());
    std::string error;
    EXPECT_FALSE(tool.Commit(scene, history, {}, error));
    EXPECT_FALSE(history.CanUndo());
    EXPECT_EQ(scene.Entities().size(), 3u);
}

TEST_F(PathPlacementTests, FlatHeadingFollowsXYAndKeepsTheSourceLayer)
{
    ASSERT_TRUE(scene.SetDimension(SceneDimension::TwoD));
    PathSettings s;
    s.offsets = {{0,10,300}};
    s.follow = true;
    const PathPlacement pathTool(scene, "lamp");
    const auto plan = pathTool.Preview(s);
    ASSERT_EQ(plan.copies.size(), 2u) << plan.error;
    EXPECT_NEAR(plan.length, 10, 0.001);
    const auto& last = plan.copies.back();
    EXPECT_EQ(last.position[2], 0);
    EXPECT_NEAR(last.position[1], 10, 0.001);
    EXPECT_NEAR(last.rotation[2], std::sqrt(0.5), 0.001);
    EXPECT_NEAR(last.rotation[3], std::sqrt(0.5), 0.001);
    std::string error;
    ASSERT_TRUE(pathTool.Commit(scene, history, s, error)) << error;
    const auto world = SceneEntityWorldTransform(scene, "lamp-2");
    EXPECT_NEAR(world.position.y, 12, 0.001);
    EXPECT_NEAR(world.position.z, -4, 0.001);
}

TEST_F(ScatterPlacementTests, FlatScatterChecksXYObstaclesAndTurnsAroundZ)
{
    ASSERT_TRUE(scene.SetDimension(SceneDimension::TwoD));
    ScatterSettings s;
    s.count = 1;
    s.offsetZ = 12;
    s.width = s.depth = 0.1;
    const ScatterPlacement tool(scene, "lamp");
    const auto plan = tool.Preview(s);
    ASSERT_EQ(plan.copies.size(), 1u) << plan.error;
    const auto& pose = plan.copies.front();
    EXPECT_NEAR(pose.position[1], 12, 0.051);
    EXPECT_EQ(pose.position[2], 0);
    EXPECT_EQ(pose.rotation[1], 0);
    EXPECT_NE(pose.rotation[2], 0);
    std::string error;
    ASSERT_TRUE(tool.Commit(scene, history, s, error)) << error;
    EXPECT_TRUE(ScatterPlacement(scene, "lamp").Preview(s).copies.empty());
    history.Undo();
    EXPECT_EQ(ScatterPlacement(scene, "lamp").Preview(s).copies.size(), 1u);
}

using ObjectBrushTests = PathPlacementTests;
constexpr std::string_view lampPalette[] = {"lamp"};

TEST_F(ObjectBrushTests, WeightedStrokeSurvivesEventSplitsAndOneUndo)
{
    const auto rock = scene.CreateEntity("Rock", "road",
        R"([{"type":"Transform","position":[1,2,3],"rotation":[0,0,0,1],"scale":[1,1,1]}])");
    ASSERT_TRUE(rock);
    const std::string_view palette[] = {"lamp", *rock};
    BrushSettings s;
    s.radius = 8;
    s.weights = {1, 3};
    s.samples = 1;
    s.spacing = 6;
    ObjectBrush whole(scene, palette, s), split(scene, palette, s);
    ASSERT_TRUE(whole.Error().empty()) << whole.Error();
    const auto pick = [&](float x, float y) { return whole.OnPlane({{x,50,y}, {0,-1,0}}); };
    whole.Trace(0, 10, pick);
    whole.Trace(120, 10, pick);
    for (int i = 0; i <= 120; ++i) split.Trace(static_cast<float>(i), 10, pick);
    ASSERT_EQ(whole.Points().size(), 16u);
    ASSERT_EQ(whole.Points().size(), split.Points().size());
    std::size_t lamps = 0;
    for (std::size_t i = 0; i < whole.Points().size(); ++i)
    {
        EXPECT_EQ(whole.Choices()[i], split.Choices()[i]);
        EXPECT_EQ(whole.Points()[i], split.Points()[i]);
        if (!whole.Choices()[i]) ++lamps;
    }
    EXPECT_GT(lamps, 0u);
    EXPECT_LT(lamps, whole.Points().size());
    EXPECT_FALSE(history.CanUndo());
    std::string error;
    const auto id = whole.Commit(scene, history, error);
    ASSERT_TRUE(id) << error;
    EXPECT_EQ(scene.Entities().size(), 5u + 16u + lamps);
    EXPECT_FALSE(split.Commit(scene, history, error));
    history.Undo();
    EXPECT_FALSE(history.CanUndo());
    ASSERT_EQ(scene.Entities().size(), 4u);
    history.Redo();
    ASSERT_EQ(scene.Save(), DocumentSaveStatus::Saved);
    SceneDocument reopened(path);
    ASSERT_TRUE(reopened.Load());
    ASSERT_TRUE(reopened.FindEntity(*id));
    for (std::size_t i = 0; i < whole.Points().size(); ++i)
    {
        const auto suffix = std::to_string(i + 1);
        const auto key = (whole.Choices()[i] ? "rock-" : "lamp-") + suffix;
        const auto* child = reopened.FindEntity(key);
        ASSERT_TRUE(child) << key;
        EXPECT_EQ(child->parentEntityId, id);
        EXPECT_EQ(SceneEntityWorldTransform(reopened, key).position, whole.Points()[i]);
        if (!whole.Choices()[i])
        {
            const auto* bulb = reopened.FindEntity("bulb-" + suffix);
            ASSERT_TRUE(bulb);
            EXPECT_EQ(bulb->parentEntityId, key);
        }
    }
}

TEST_F(ObjectBrushTests, UsesVisibleMeshNormalAndRejectsSteepFacesAndMisses)
{
    using SagaEngine::Math::Vec3;
    const ViewportPickMesh mesh({{-10,-5,-10}, {10,5,-10}, {0,0,10}}, {0,1,2});
    const ViewportRay ray{{0,10,0}, {0,-1,0}};
    const auto hit = mesh.Intersect(ray, {}, 0, 20);
    ASSERT_TRUE(hit);
    const GizmoVertexSource source{mesh.Positions(), mesh.Indices(), {}, 1};
    const auto face = source.SurfaceAt(ray, *hit);
    ASSERT_TRUE(face);
    BrushSettings s;
    s.surface = true;
    s.maxSlope = 20;
    s.samples = 1;
    s.offset = 1;
    ObjectBrush blocked(scene, lampPalette, s);
    blocked.Trace(10, 10, [&](float,float) { return face; });
    EXPECT_TRUE(blocked.Points().empty());
    EXPECT_FALSE(blocked.OnPlane(ray));
    std::string error;
    EXPECT_FALSE(blocked.Commit(scene, history, error));
    EXPECT_FALSE(history.CanUndo());
    s.maxSlope = 30;
    ObjectBrush brush(scene, lampPalette, s);
    brush.Trace(10, 10, [&](float,float) { return std::optional<GizmoSurface>{}; });
    EXPECT_TRUE(brush.Points().empty());
    brush.Trace(24, 10, [&](float,float) { return face; });
    ASSERT_EQ(brush.Points().size(), 1u);
    ASSERT_TRUE(brush.Commit(scene, history, error)) << error;
    const auto world = SceneEntityWorldTransform(scene, "lamp-1");
    EXPECT_LT((world.position - (face->point + face->normal)).Length(), 0.0001f);
    EXPECT_LT((world.TransformVector(Vec3::Up()).Normalized() - face->normal).Length(), 0.0001f);
}

TEST_F(ObjectBrushTests, PriorStrokeUsesCurrentWorldPivotsAndSkipsDescendants)
{
    BrushSettings settings;
    settings.samples = 1;
    settings.spacing = 2;
    ObjectBrush first(scene, lampPalette, settings);
    const auto pick = [&](float x, float z) { return first.OnPlane({{x,50,z}, {0,-1,0}}); };
    first.Trace(-8, 12, pick);
    std::string error;
    const auto id = first.Commit(scene, history, error);
    ASSERT_TRUE(id) << error;
    const std::string groups[] = {*id};
    const auto allowed = [&](float x, float z)
    {
        ObjectBrush brush(scene, lampPalette, settings, groups);
        brush.Trace(x, z, pick);
        return !brush.Points().empty();
    };
    EXPECT_FALSE(allowed(-8, 12));
    EXPECT_FALSE(allowed(-9, 11));
    EXPECT_TRUE(allowed(-10, 12));
    ASSERT_TRUE(scene.FindEntity(*id));
    auto moved = *scene.FindEntity(*id)->transform;
    moved.position[0] += 20;
    ASSERT_TRUE(scene.SetTransform(*id, moved));
    EXPECT_TRUE(allowed(-8, 12));
    EXPECT_FALSE(allowed(12, 12));
    ASSERT_TRUE(scene.FindEntity("bulb-1"));
    auto light = *scene.FindEntity("bulb-1")->transform;
    light.position[0] += 10;
    ASSERT_TRUE(scene.SetTransform("bulb-1", light));
    EXPECT_TRUE(allowed(32, 12));
    ASSERT_TRUE(scene.DeleteEntities({*id}));
    EXPECT_TRUE(allowed(12, 12));
}

TEST_F(ObjectBrushTests, FlatSpacingIncludesYAndPreservesDepth)
{
    ASSERT_TRUE(scene.SetDimension(SceneDimension::TwoD));
    BrushSettings s;
    s.samples = 1;
    ObjectBrush brush(scene, lampPalette, s);
    EXPECT_FALSE(brush.OnPlane({{0,0,15}, {0,0,1}}));
    EXPECT_FALSE(brush.OnPlane({{0,0,15}, {1,0,0}}));
    const auto pick = [&](float x, float y) { return brush.OnPlane({{x,y,15}, {0,0,-1}}); };
    brush.Trace(10, 0, pick);
    brush.Trace(10, 28, pick);
    ASSERT_EQ(brush.Points().size(), 3u);
    std::string error;
    ASSERT_TRUE(brush.Commit(scene, history, error)) << error;
    EXPECT_EQ(SceneEntityWorldTransform(scene, "lamp-3").position, (SagaEngine::Math::Vec3{10,28,-4}));
    s.surface = true;
    EXPECT_FALSE(ObjectBrush(scene, lampPalette, s).Error().empty());
}

TEST_F(ObjectBrushTests, InvalidPalettesDoNotEditAndCapacityCountsChildren)
{
    const std::string_view duplicate[] = {"lamp", "lamp"};
    const std::string_view nested[] = {"lamp", "bulb"};
    EXPECT_FALSE(ObjectBrush(scene, duplicate, {}).Error().empty());
    EXPECT_FALSE(ObjectBrush(scene, nested, {}).Error().empty());
    BrushSettings s;
    s.weights = {0};
    EXPECT_FALSE(ObjectBrush(scene, lampPalette, s).Error().empty());
    s.weights = {1};
    s.radius = 8;
    s.samples = 1;
    ObjectBrush brush(scene, lampPalette, s);
    const auto pick = [&](float x, float y) { return brush.OnPlane({{x,50,y}, {0,-1,0}}); };
    for (int i = 0; i < 600; ++i) brush.Trace(4.f * i, 1, pick);
    EXPECT_TRUE(brush.Full());
    EXPECT_EQ(brush.Points().size(), 512u);
    EXPECT_FALSE(scene.Snapshot().dirty);
    EXPECT_FALSE(history.CanUndo());
}
}
}
