// SPDX-License-Identifier: MPL-2.0
#include "SagaEditor/Gizmos/GizmoPlacement.h"
#include "SagaEditor/Gizmos/TransformGizmo.h"
#include "SagaEditor/Commands/UndoRedoStack.h"
#include "SagaEditor/SceneEditing/SceneDocumentTransaction.h"
#include "SagaEditor/SceneEditing/SceneLayoutSelection.h"
#include "SagaEditor/SceneEditing/SceneTransformSelection.h"
#include <cmath>
#include "SagaEditor/Viewport/ViewportRay.h"
#include "SagaEditor/SceneEditing/SceneSelectionIdentity.h"

#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <nlohmann/json.hpp>

#include <gtest/gtest.h>
#include <algorithm>
#include <limits>
#include <vector>

namespace
{
using SagaEditor::GizmoVertexSource;
using SagaEngine::Math::Transform;
using SagaEngine::Math::Vec3;
constexpr std::uint32_t kDropFloorIndices[] = {0, 1, 2, 2, 1, 3};
using SagaEditor::DropToGround;

const Vec3 kDropBox[] = {
    {-1,-1,-1}, {1,-1,-1}, {-1,-1,1}, {1,-1,1},
    {-1, 1,-1}, {1, 1,-1}, {-1, 1,1}, {1, 1,1}};
constexpr std::uint32_t kDropBoxIndices[] = {
    0,1,2, 2,1,3, 4,6,5, 5,6,7, 0,4,1, 1,4,5,
    2,3,6, 6,3,7, 0,2,4, 4,2,6, 1,5,3, 3,5,7};
const Vec3 kDropFloor[] = {{-10,0,-10}, {10,0,-10}, {-10,0,10}, {10,0,10}};
constexpr std::uint32_t kDropTriangle[] = {0, 1, 2};

GizmoVertexSource GroundAt(float y, std::uint32_t token = 2)
{
    Transform world;
    world.position = {0, y, 0};
    return {kDropFloor, kDropFloorIndices, world, token};
}

GizmoVertexSource BoxAt(float y)
{
    Transform world;
    world.position = {0, y, 0};
    return {kDropBox, kDropBoxIndices, world, 1u};
}

SagaEditor::SceneTransformReadModel LocalAt(float y)
{
    auto local = SagaEditor::SceneTransformReadModel{};
    local.position[1] = y;
    return local;
}
}

// Keep the original suite name so existing test filters still run these cases.
TEST(TransformGizmoTests, DropStopsAtBoxBottomAndIsIdempotent)
{
    const GizmoVertexSource floor[] = {GroundAt(0)};
    const auto first = DropToGround(LocalAt(5), Transform{}, BoxAt(5), floor, 4.f);
    ASSERT_TRUE(first);
    EXPECT_DOUBLE_EQ(first->distance, 4.0);
    EXPECT_DOUBLE_EQ(first->local.position[1], 1.0);
    EXPECT_FLOAT_EQ(first->contact.y, 0.f);
    EXPECT_FALSE(DropToGround(LocalAt(5), Transform{}, BoxAt(5), floor, 3.99f));
    const auto again = DropToGround(first->local, Transform{}, BoxAt(1), floor, 0.f);
    ASSERT_TRUE(again);
    EXPECT_DOUBLE_EQ(again->distance, 0.0);
    EXPECT_EQ(again->local.position, first->local.position);
}

TEST(TransformGizmoTests, DropFindsSmallPlatformAwayFromPivotAndAllBoxCorners)
{
    const Vec3 ledge[] = {{0.25f,2,0.25f}, {0.75f,2,0.25f}, {0.25f,2,0.75f}};
    const GizmoVertexSource platform{ledge, kDropTriangle, Transform{}, 7u};
    const auto box = BoxAt(5);
    const GizmoVertexSource scene[] = {box, GroundAt(0), GroundAt(9), platform};
    const auto result = DropToGround(LocalAt(5), Transform{}, box, scene, 10.f);
    ASSERT_TRUE(result);
    EXPECT_EQ(result->groundInstance, 7u);
    EXPECT_DOUBLE_EQ(result->distance, 2.0);
    EXPECT_GE(result->contact.x, 0.25f);
    EXPECT_GE(result->contact.z, 0.25f);
}

TEST(TransformGizmoTests, DropFindsCrossingEdgesWithNoContainedCorners)
{
    const Vec3 beam[] = {{-3,0,-0.1f}, {3,0,-0.1f}, {0,0,0.1f}};
    const Vec3 rail[] = {{0.4f,1,-3}, {0.6f,1,-3}, {0.5f,1,3}};
    Transform world;
    world.position = {0,4,0};
    const GizmoVertexSource moving{beam, kDropTriangle, world, 1u};
    const GizmoVertexSource scene[] = {{rail, kDropTriangle, Transform{}, 2u}};
    const auto result = DropToGround(LocalAt(4), Transform{}, moving, scene, 5.f);
    ASSERT_TRUE(result);
    EXPECT_NEAR(result->distance, 3.0, 1.e-6);
    EXPECT_GE(result->contact.x, 0.4f);
    EXPECT_LE(result->contact.x, 0.6f);
}

TEST(TransformGizmoTests, DropChoosesHighestPointOfSlopeUnderFootprintInEitherWinding)
{
    const Vec3 ramp[] = {{-8,-3,-8}, {8,5,-8}, {0,1,8}};
    const std::uint32_t reversed[] = {2, 1, 0};
    const GizmoVertexSource a{ramp, kDropTriangle, Transform{}, 8u};
    const GizmoVertexSource b{ramp, reversed, Transform{}, 5u};
    for (const auto& surface : {a, b})
    {
        const auto hit = DropToGround(LocalAt(5), Transform{}, BoxAt(5), {&surface, 1}, 10.f);
        ASSERT_TRUE(hit);
        EXPECT_NEAR(hit->distance, 2.5, 1.e-6);
        EXPECT_NEAR(hit->contact.x, 1.f, 1.e-6f);
        EXPECT_NEAR(hit->contact.y, 1.5f, 1.e-6f);
    }
}

TEST(TransformGizmoTests, DropPreservesRotationAndScaleThroughMirroredParent)
{
    Transform parent, child;
    parent.position = {0, 10, 0};
    parent.scale = {2, -3, 1};
    parent.rotation = SagaEngine::Math::Quat::FromAxisAngle({0,0,1}, 1.57079633f);
    child.scale = {-1.5f, 1, 1};
    child.rotation = SagaEngine::Math::Quat::FromAxisAngle({0,0,1}, 0.78539816f);
    auto local = SagaEditor::SceneTransformReadModel{};
    local.scale[0] = -1.5;
    local.rotation = {child.rotation.x, child.rotation.y, child.rotation.z, child.rotation.w};
    const GizmoVertexSource moving{kDropBox, kDropBoxIndices, parent.CombineWith(child), 1u};
    const GizmoVertexSource scene[] = {GroundAt(0)};
    const auto hit = DropToGround(local, parent, moving, scene, 20.f);
    ASSERT_TRUE(hit);
    EXPECT_EQ(hit->local.rotation, local.rotation);
    EXPECT_EQ(hit->local.scale, local.scale);
    const auto& p = hit->local.position;
    child.position = {float(p[0]), float(p[1]), float(p[2])};
    const auto pivot = parent.TransformPoint(child.position);
    EXPECT_NEAR(pivot.x, 0.f, 1.e-4f);
    EXPECT_NEAR(pivot.z, 0.f, 1.e-4f);
    float bottom = std::numeric_limits<float>::infinity();
    for (const auto& point : kDropBox)
        bottom = (std::min)(bottom, parent.TransformPoint(child.TransformPoint(point)).y);
    EXPECT_NEAR(bottom, 0.f, 1.e-4f);
}

TEST(TransformGizmoTests, DropIgnoresSelfWallsAndOverheadSurfacesAndBreaksTiesByToken)
{
    const Vec3 wall[] = {{0,0,-1}, {0,9,-1}, {0,0,1}};
    const auto box = BoxAt(5);
    const GizmoVertexSource blockers[] = {box, GroundAt(10), {wall, kDropTriangle, Transform{}, 4u}};
    EXPECT_FALSE(DropToGround(LocalAt(5), Transform{}, box, blockers, 20.f));
    const GizmoVertexSource scene[] = {GroundAt(0, 9), GroundAt(0, 3)};
    const auto hit = DropToGround(LocalAt(5), Transform{}, box, scene, 10.f);
    ASSERT_TRUE(hit);
    EXPECT_EQ(hit->groundInstance, 3u);
    EXPECT_EQ(hit->groundTriangle, 0u);
}

TEST(TransformGizmoTests, DropRejectsCrossingsSingularParentsAndBrokenInput)
{
    const auto box = BoxAt(5);
    const auto local = LocalAt(5);
    const GizmoVertexSource crossing[] = {GroundAt(0), GroundAt(5)};
    EXPECT_FALSE(DropToGround(local, Transform{}, box, crossing, 10.f));
    const GizmoVertexSource floor[] = {GroundAt(0)};
    Transform singular;
    singular.scale = {1,0,1};
    EXPECT_FALSE(DropToGround(local, singular, box, floor, 10.f));
    EXPECT_FALSE(DropToGround(local, Transform{}, box, floor, -1.f));
    EXPECT_FALSE(DropToGround(local, Transform{}, box, floor, std::numeric_limits<float>::quiet_NaN()));
    EXPECT_FALSE(DropToGround(local, Transform{}, box, {}, 10.f));
    auto broken = box;
    const std::uint32_t bad[] = {0, 1, 99};
    broken.indices = bad;
    EXPECT_FALSE(DropToGround(local, Transform{}, broken, floor, 10.f));
    broken.indices = {};
    EXPECT_FALSE(DropToGround(local, Transform{}, broken, floor, 10.f));
}

namespace
{
using SagaEditor::AlignSelection;
using SagaEditor::DistributeSelection;
using SagaEditor::DropSelectionToGround;
using SagaEditor::GizmoAlignment;
using SagaEditor::GizmoDistribution;
using SagaEditor::GizmoLayoutAxis;
using SagaEditor::GizmoSelectionRoot;

GizmoVertexSource LayoutBox(std::uint32_t token, float x, float halfWidth = 1.f, float y = 0.f)
{
    Transform world;
    world.position = {x, y, 0};
    world.scale = {halfWidth, 1, 1};
    return {kDropBox, kDropBoxIndices, world, token};
}

GizmoSelectionRoot LayoutRoot(const GizmoVertexSource& box, float x, float y = 0.f)
{
    auto local = LocalAt(y);
    local.position[0] = x;
    return {box.instance, local, Transform{}, {&box, 1}};
}
}

TEST(TransformGizmoTests, TranslationArrowsFollowCapturedHandleDuringMotion)
{
    SagaEditor::ViewportCamera camera;
    camera.pivot = {0.0f, 1.0f, 0.0f};
    camera.orbitRadius = 10.0f;
    camera.pitchRadians = -0.25;
    SagaEditor::TransformGizmo gizmo;
    const auto config = SagaEditor::TransformGizmo::ConfigFor(camera, {}, 600.0f);
    const auto grab = SagaEditor::WorldToScreen(camera, {config.axisLength * 0.7f, 0, 0}, 800, 600);
    ASSERT_TRUE(grab);
    const auto ray = SagaEditor::ScreenToWorldRay(camera, (*grab)[0], (*grab)[1], 800, 600);
    ASSERT_TRUE(gizmo.BeginDrag(ray, Transform{}, {}, config));
    for (const float x : {0.0f, 0.5f, 2.0f})
    {
        const Vec3 origin{x, 0.0f, 0.0f};
        const auto live = SagaEditor::TransformGizmo::ConfigFor(camera, origin, 600.0f);
        const auto lines = gizmo.Draw(camera, origin, live, 800, 600, gizmo.ActiveHandle());
        const auto centre = SagaEditor::WorldToScreen(camera, origin, 800, 600);
        ASSERT_TRUE(centre);
        EXPECT_GE(std::count_if(lines.begin(), lines.end(), [&](const auto& line)
            { return line.from == *centre; }), 3);
        EXPECT_TRUE(gizmo.IsDragging());
    }
    gizmo.EndDrag();
}

namespace
{
class SceneLayoutTests : public ::testing::Test
{
protected:
    const std::filesystem::path path = std::filesystem::temp_directory_path() /
        ("saga-layout-" + std::to_string(
            std::chrono::steady_clock::now().time_since_epoch().count()) + ".json");
    SagaEditor::SceneDocument document{path};
    SagaEditor::UndoRedoStack journal;
    SagaEditor::SceneDocumentTransaction transaction{document, journal};
    const GizmoVertexSource boxes[3] = {LayoutBox(1, 0), LayoutBox(2, 3, 2), LayoutBox(3, 12, 3)};
    GizmoSelectionRoot roots[3] = {LayoutRoot(boxes[0], 0), LayoutRoot(boxes[1], 3),
                                   LayoutRoot(boxes[2], 12)};

    void SetUp() override
    {
        std::ofstream(path) << R"({"schemaVersion":2,"sceneId":"main","entities":[
          {"entityId":"a","name":"A","components":[
            {"type":"Transform","position":[0,0,0],"rotation":[0,0,0,1],"scale":[1,1,1]}]},
          {"entityId":"b","name":"B","components":[
            {"type":"Transform","position":[3,0,0],"rotation":[0,0,0,1],"scale":[1,1,1]}]},
          {"entityId":"c","name":"C","components":[
            {"type":"Transform","position":[12,0,0],"rotation":[0,0,0,1],"scale":[1,1,1]}]}
        ]})";
        ASSERT_TRUE(document.Load());
        const char* ids[] = {"a", "b", "c"};
        for (std::size_t i = 0; i < 3; ++i)
            roots[i].id = SagaEditor::SceneSelectionId(document.SceneId(), ids[i]);
    }

    void TearDown() override
    {
        std::error_code ignored;
        std::filesystem::remove(path, ignored);
    }

    void ExpectX(const SagaEditor::SceneDocument& scene, double a, double b, double c)
    {
        const char* ids[] = {"a", "b", "c"};
        const double expected[] = {a, b, c};
        for (std::size_t i = 0; i < 3; ++i)
        {
            const auto* entity = scene.FindEntity(ids[i]);
            ASSERT_NE(entity, nullptr);
            ASSERT_TRUE(entity->transform);
            EXPECT_DOUBLE_EQ(entity->transform->position[0], expected[i]);
        }
    }
};
}

TEST_F(SceneLayoutTests, DragPreviewIsAbsoluteAndOneUndoRestoresTheWholeGroup)
{
    using namespace SagaEditor;
    const SelectableId ids[]{roots[0].id, roots[1].id, roots[2].id};
    auto drag = SceneTransformSelection::Capture(document, ids, false);
    ASSERT_TRUE(drag);
    EXPECT_FLOAT_EQ(drag->Pivot().x, 5.f);
    SceneTransformReadModel delta;
    ASSERT_TRUE(drag->Preview(delta));
    EXPECT_TRUE(drag->Edits().empty());
    EXPECT_FALSE(transaction.SetTransforms(drag->Edits()));
    const SceneTransformEdit* storage = nullptr;
    for (int i = 1; i <= 100; ++i)
    {
        delta.position[0] = i;
        ASSERT_TRUE(drag->Preview(delta));
        ASSERT_EQ(drag->Edits().size(), 3u);
        if (i == 1) storage = drag->Edits().data();
        EXPECT_EQ(storage, drag->Edits().data());
    }
    ExpectX(document, 0, 3, 12);
    EXPECT_FALSE(document.Snapshot().dirty);
    EXPECT_FALSE(document.CanUndo());
    ASSERT_EQ(drag->Edits().size(), 3u);
    ASSERT_TRUE(transaction.SetTransforms(drag->Edits()));
    ExpectX(document, 100, 103, 112);
    EXPECT_EQ(journal.GetUndoLabel(), "Transform Selection");
    journal.Undo();
    ExpectX(document, 0, 3, 12);
    EXPECT_FALSE(journal.CanUndo());

    // A cancelled preview or an invalid batch must preserve the redo branch.
    drag->ResetPreview();
    EXPECT_TRUE(drag->Edits().empty());
    ASSERT_TRUE(drag->Preview(delta));
    auto broken = drag->Edits();
    broken.back().transform.scale[2] = std::numeric_limits<double>::infinity();
    EXPECT_FALSE(transaction.SetTransforms(broken));
    broken = drag->Edits();
    broken.back().entityId = "missing";
    EXPECT_FALSE(transaction.SetTransforms(broken));
    broken.back().entityId = "a";
    EXPECT_FALSE(transaction.SetTransforms(broken));
    ExpectX(document, 0, 3, 12);
    journal.Redo();
    ExpectX(document, 100, 103, 112);
}

TEST_F(SceneLayoutTests, ActivePivotUsesTheFirstPickEvenWhenItsParentIsSelected)
{
    using namespace SagaEditor;
    ASSERT_TRUE(transaction.SetParent("c", std::string("a")));
    const SelectableId ids[]{roots[2].id, roots[0].id, roots[1].id};
    SelectionPivot pivot;
    pivot.mode = SelectionPivotMode::Active;
    auto drag = SceneTransformSelection::Capture(document, ids, false, pivot);
    ASSERT_TRUE(drag);
    EXPECT_FLOAT_EQ(drag->Pivot().x, 12.f);
    SceneTransformReadModel delta;
    delta.rotation = {0, 0, 1, 0};
    ASSERT_TRUE(drag->Preview(delta));
    ASSERT_EQ(drag->Edits().size(), 2u);
    ASSERT_TRUE(transaction.SetTransforms(drag->Edits()));
    ExpectX(document, 24, 21, 12);
    EXPECT_FLOAT_EQ(SceneEntityWorldTransform(document, "c").position.x, 12.f);
    journal.Undo();
    ExpectX(document, 0, 3, 12);
}

TEST_F(SceneLayoutTests, IndividualOriginsKeepEachRootInPlaceAndMoveItsChildren)
{
    using namespace SagaEditor;
    ASSERT_TRUE(transaction.SetParent("c", std::string("b")));
    const SelectableId ids[]{roots[0].id, roots[1].id};
    SelectionPivot pivot;
    pivot.mode = SelectionPivotMode::Individual;
    auto drag = SceneTransformSelection::Capture(document, ids, false, pivot);
    ASSERT_TRUE(drag);
    EditorRenderEntitySnapshot child;
    child.sceneEntityId = "c";
    child.worldTransform = SceneEntityWorldTransform(document, "c");
    SceneTransformReadModel delta;
    delta.scale[0] = 2;
    ASSERT_TRUE(drag->Preview(delta));
    const auto preview = drag->PreviewWorld(child);
    EXPECT_FLOAT_EQ(preview.position.x, 3.f + 2.f * (child.worldTransform.position.x - 3.f));
    ASSERT_TRUE(transaction.SetTransforms(drag->Edits()));
    EXPECT_FLOAT_EQ(SceneEntityWorldTransform(document, "a").position.x, 0.f);
    EXPECT_FLOAT_EQ(SceneEntityWorldTransform(document, "b").position.x, 3.f);
    EXPECT_EQ(SceneEntityWorldTransform(document, "c"), preview);
    journal.Undo();
    EXPECT_EQ(SceneEntityWorldTransform(document, "c"), child.worldTransform);
    delta = {};
    delta.rotation = {0, 0, 1, 0};
    ASSERT_TRUE(drag->Preview(delta));
    EXPECT_FLOAT_EQ(drag->PreviewWorld(child).position.x, 6.f - child.worldTransform.position.x);
    delta = {};
    delta.position[0] = 4;
    ASSERT_TRUE(drag->Preview(delta));
    EXPECT_FLOAT_EQ(drag->PreviewWorld(child).position.x, child.worldTransform.position.x + 4.f);
}

TEST_F(SceneLayoutTests, PivotEditRespectsLocalAxesAndTheScenePlane)
{
    using namespace SagaEditor;
    const SelectableId ids[]{roots[1].id};
    auto local = *document.FindEntity("b")->transform;
    local.rotation = {0, 0, 1, 0};
    ASSERT_TRUE(transaction.SetTransform("b", local));
    auto drag = SceneTransformSelection::Capture(document, ids, true);
    ASSERT_TRUE(drag);
    SceneTransformReadModel delta;
    delta.position[0] = 2;
    drag->PreviewPivot(delta);
    EXPECT_FLOAT_EQ(drag->Pivot().x, 1.f);
    EXPECT_TRUE(drag->Edits().empty());

    ASSERT_TRUE(transaction.SetDimension(SceneDimension::TwoD));
    SelectionPivot pivot;
    ASSERT_TRUE(pivot.SetWorldPoint(document, ResolveSceneLayoutSelection(document, ids), {4, 5, 7}));
    drag = SceneTransformSelection::Capture(document, ids, true, pivot);
    ASSERT_TRUE(drag);
    EXPECT_FLOAT_EQ(drag->Pivot().x, 4.f);
    EXPECT_FLOAT_EQ(drag->Pivot().y, 5.f);
    EXPECT_FLOAT_EQ(drag->Pivot().z, 0.f);
    delta = {};
    delta.position[2] = 1;
    drag->PreviewPivot(delta);
    EXPECT_FLOAT_EQ(drag->Pivot().z, 0.f);
    EXPECT_TRUE(drag->Edits().empty());
}

TEST_F(SceneLayoutTests, VertexProbeUsesTheUnsnappedPivotAndTheOriginalLocalAxes)
{
    using namespace SagaEditor;
    const SelectableId ids[]{roots[1].id};
    auto local = *document.FindEntity("b")->transform;
    local.rotation = {0, 0, 1, 0};
    ASSERT_TRUE(transaction.SetTransform("b", local));
    auto drag = SceneTransformSelection::Capture(document, ids, true);
    ASSERT_TRUE(drag);
    ViewportCamera camera;
    camera.SnapToAxis(AxisSnap::Front);
    camera.pivot = drag->Frame().pivot;
    const auto config = TransformGizmo::ConfigFor(camera, camera.pivot, 600);
    const float grab = config.axisLength * .7f;
    const auto ray = [&](float dx) { return ViewportRay{{3.f - grab - dx, 0, 10}, {0, 0, -1}}; };
    TransformGizmo gizmo;
    ASSERT_TRUE(gizmo.BeginDrag(drag->Frame().ToLocal(ray(0)), {}, {}, config));
    ASSERT_EQ(gizmo.ActiveHandle(), GizmoHandle::AxisX);
    const Vec3 corners[] = {{2.625f, 0, 0}, {4, -1, 0}, {4, 1, 0}};
    const std::uint32_t indices[] = {0, 1, 2};
    int queries = 0;
    const auto pick = [&](const ViewportRay& probe) -> std::optional<SelectionMeshHit>
    {
        EXPECT_NEAR(probe.origin.x, 2.7f, 1.e-4f);
        if (++queries > 1) return {};
        return SelectionMeshHit{{corners, indices, {}, 9}, {0, probe.origin.z, {1, 0, 0}}};
    };
    TransformGizmoSnap snap;
    bool snapped = false;
    const auto update = [&]
    {
        return drag->DragDelta(gizmo, ray(.3f), camera, 800, 600,
                               snap, MoveSnapMode::Vertex, pick, &snapped);
    };
    const auto unsnapped = update();
    ASSERT_TRUE(unsnapped);
    EXPECT_EQ(queries, 0);
    EXPECT_NEAR(unsnapped->position[0], .3, 1.e-5);
    snap.enabled = true;
    const auto hit = update();
    ASSERT_TRUE(hit && snapped && gizmo.ActiveSnapId());
    ASSERT_TRUE(drag->Preview(*hit));
    EXPECT_FLOAT_EQ(drag->Pivot().x, 2.625f);
    const auto miss = update();
    ASSERT_TRUE(miss);
    EXPECT_NEAR(miss->position[0], .3, 1.e-5);
    EXPECT_FALSE(gizmo.ActiveSnapId());
    EXPECT_FALSE(snapped);
    EXPECT_EQ(queries, 2);
    ExpectX(document, 0, 3, 12);
}

TEST_F(SceneLayoutTests, SnapRadiusUsesTheViewportScaleAndClearsTheLatch)
{
    using namespace SagaEditor;
    const SelectableId ids[]{roots[0].id};
    auto drag = SceneTransformSelection::Capture(document, ids, false);
    ASSERT_TRUE(drag);
    ViewportCamera camera;
    camera.SnapToAxis(AxisSnap::Front);
    camera.orthoHalfHeight = 5.f;
    const auto config = TransformGizmo::ConfigFor(camera, {}, 600);
    const float x = config.axisLength * .7f;
    TransformGizmo gizmo;
    ASSERT_TRUE(gizmo.BeginDrag({{x, 0, 10}, {0, 0, -1}}, {}, {}, config));
    const Vec3 corners[] = {{.6f, 0, 0}, {-1, -1, 0}, {-1, 1, 0}};
    const std::uint32_t indices[] = {0, 1, 2};
    TransformGizmoSnap snap;
    snap.enabled = true;
    int queries = 0;
    const auto verify = [&](float radius, float height, bool expected)
    {
        snap.featureRadiusPixels = radius;
        bool held = false;
        const auto delta = drag->DragDelta(gizmo, {{x + .5f, 0, 10}, {0, 0, -1}}, camera,
            height, height, snap, MoveSnapMode::Vertex, [&](const ViewportRay& ray)
            {
                ++queries;
                return SelectionMeshHit{{corners, indices, {}, 3}, {0, ray.origin.z, {1, 0, 0}}};
            }, &held);
        ASSERT_TRUE(delta);
        EXPECT_EQ(held, expected);
        EXPECT_EQ(gizmo.ActiveSnapId().has_value(), expected);
        EXPECT_NEAR(delta->position[0], expected ? .6 : .5, 1.e-5);
    };
    verify(8, 600, true);
    verify(4, 600, false);
    verify(8, 1200, false);
    verify(16, 1200, true);
    verify(0, 600, false);
    verify(std::numeric_limits<float>::quiet_NaN(), 600, false);
    EXPECT_EQ(queries, 4);
}

TEST_F(SceneLayoutTests, EdgeAndGridModesRespectCustomPivotAndConstrainedAxis)
{
    using namespace SagaEditor;
    const SelectableId ids[]{roots[0].id, roots[1].id};
    SelectionPivot pivot;
    ASSERT_TRUE(pivot.SetWorldPoint(document, ResolveSceneLayoutSelection(document, ids), {1.25f, 0, 0}));
    auto drag = SceneTransformSelection::Capture(document, ids, false, pivot);
    ASSERT_TRUE(drag);
    ViewportCamera camera;
    camera.SnapToAxis(AxisSnap::Front);
    camera.pivot = drag->Pivot();
    const auto config = TransformGizmo::ConfigFor(camera, camera.pivot, 600);
    const float x = camera.pivot.x + config.axisLength * .7f;
    TransformGizmo gizmo;
    ASSERT_TRUE(gizmo.BeginDrag(drag->Frame().ToLocal({{x, 0, 10}, {0, 0, -1}}), {}, {}, config));
    const Vec3 corners[] = {{.6f, -.95f, 0}, {2.6f, 1.05f, 0}, {3, -2, 0}};
    const std::uint32_t indices[] = {0, 1, 2};
    TransformGizmoSnap snap;
    snap.enabled = true;
    int queries = 0;
    const auto check = [&](MoveSnapMode mode, double expected)
    {
        const auto delta = drag->DragDelta(gizmo, {{x + .37f, 0, 10}, {0, 0, -1}}, camera, 800, 600,
            snap, mode, [&](const ViewportRay& ray)
            {
                ++queries;
                return SelectionMeshHit{{corners, indices, {}, 8}, {0, ray.origin.z, {0, 0, 0}}};
            });
        ASSERT_TRUE(delta);
        EXPECT_NEAR(delta->position[0], expected, 1.e-5);
        EXPECT_DOUBLE_EQ(delta->position[1], 0);
        ASSERT_TRUE(drag->Preview(*delta));
        ASSERT_EQ(drag->Edits().size(), 2u);
        EXPECT_NEAR(drag->Edits()[1].transform.position[0] - drag->Edits()[0].transform.position[0],
                    3., 1.e-5);
    };
    check(MoveSnapMode::Increment, .5);
    check(MoveSnapMode::Grid, .25);
    EXPECT_EQ(queries, 0);
    check(MoveSnapMode::Edge, .335);
    check(MoveSnapMode::Midpoint, .35);
    EXPECT_EQ(queries, 2);
    ExpectX(document, 0, 3, 12);
}

TEST_F(SceneLayoutTests, SurfaceUsesCursorAndRotatesTheGroupOnlyInThreeDimensions)
{
    using namespace SagaEditor;
    const SelectableId ids[]{roots[0].id, roots[1].id};
    const Vec3 corners[] = {{-5, -5, 2}, {10, -5, 2}, {3, 8, 2}};
    const std::uint32_t indices[] = {0, 1, 2};
    for (const bool flat : {false, true})
    {
        if (flat) { ASSERT_TRUE(transaction.SetDimension(SceneDimension::TwoD)); }
        auto drag = SceneTransformSelection::Capture(document, ids, false);
        ASSERT_TRUE(drag);
        ViewportCamera camera;
        camera.SnapToAxis(AxisSnap::Front);
        camera.pivot = drag->Pivot();
        const auto config = TransformGizmo::ConfigFor(camera, camera.pivot, 600);
        const float x = camera.pivot.x + config.axisLength * .7f;
        TransformGizmo gizmo;
        ASSERT_TRUE(gizmo.BeginDrag(drag->Frame().ToLocal({{x, 0, 10}, {0, 0, -1}}), {}, {}, config));
        TransformGizmoSnap snap;
        snap.enabled = true;
        int queries = 0;
        for (const auto mode : {MoveSnapMode::Surface, MoveSnapMode::AlignSurface})
        {
            const auto delta = drag->DragDelta(gizmo, {{4, 1, 10}, {0, 0, -1}}, camera, 800, 600,
                snap, mode, [&](const ViewportRay&)
                {
                    ++queries;
                    return SelectionMeshHit{{corners, indices, {}, 4}, {0, 8, {0, 0, 0}}};
                });
            ASSERT_TRUE(delta);
            ASSERT_TRUE(drag->Preview(*delta));
            if (flat)
            {
                EXPECT_FLOAT_EQ(drag->Pivot().z, 0.f);
                EXPECT_EQ(queries, 0);
                continue;
            }
            EXPECT_EQ(drag->Pivot(), Vec3(4, 1, 2));
            ASSERT_EQ(drag->Edits().size(), 2u);
            const auto& q = drag->Edits().front().transform.rotation;
            const SagaEngine::Math::Quat rotation{float(q[0]), float(q[1]), float(q[2]), float(q[3])};
            EXPECT_NEAR(rotation.Rotate({0, 1, 0}).z, mode == MoveSnapMode::Surface ? 0.f : 1.f, 1.e-5f);
        }
    }
}

TEST_F(SceneLayoutTests, SnappedPivotDragLeavesTheSceneAndHistoryUntouched)
{
    using namespace SagaEditor;
    const SelectableId ids[]{roots[0].id};
    auto drag = SceneTransformSelection::Capture(document, ids, false);
    ASSERT_TRUE(drag);
    ViewportCamera camera;
    camera.pivot = {0, 1, 0};
    camera.orbitRadius = 10.f;
    camera.pitchRadians = -0.25;
    TransformGizmo gizmo;
    const auto config = TransformGizmo::ConfigFor(camera, {}, 600.f);
    const float grab = config.axisLength * .7f;
    const auto start = WorldToScreen(camera, {grab, 0, 0}, 800, 600);
    const auto end = WorldToScreen(camera, {grab + 1.f, 0, 0}, 800, 600);
    ASSERT_TRUE(start && end);
    const auto ray = [&](const auto& p)
    {
        return drag->Frame().ToLocal(ScreenToWorldRay(camera, p[0], p[1], 800, 600));
    };
    ASSERT_TRUE(gizmo.BeginDrag(ray(*start), {}, {}, config));
    TransformGizmoSnap snap;
    snap.enabled = true;
    const auto delta = gizmo.UpdateDrag(ray(*end), snap);
    ASSERT_TRUE(delta);
    drag->PreviewPivot(*delta);
    EXPECT_GT(drag->Pivot().x, 0.f);
    EXPECT_FLOAT_EQ(drag->Pivot().x, static_cast<float>(delta->position[0]));
    EXPECT_TRUE(drag->Edits().empty());
    drag->ResetPreview();
    gizmo.EndDrag();
    EXPECT_EQ(drag->Pivot(), Vec3::Zero());
    ExpectX(document, 0, 3, 12);
    EXPECT_FALSE(document.Snapshot().dirty);
    EXPECT_FALSE(document.CanUndo());
    EXPECT_FALSE(journal.CanUndo());
}

TEST_F(SceneLayoutTests, CustomPivotFollowsThePrimaryThroughMoveUndoAndRotation)
{
    using namespace SagaEditor;
    const SelectableId ids[]{roots[1].id, roots[0].id};
    SelectionPivot pivot;
    const auto layout = ResolveSceneLayoutSelection(document, ids);
    ASSERT_TRUE(pivot.SetWorldPoint(document, layout, {4, 0, 0}));
    EXPECT_FALSE(pivot.SetWorldPoint(document, layout, {std::numeric_limits<float>::infinity(), 0, 0}));
    ASSERT_TRUE(pivot.localPoint);
    EXPECT_FLOAT_EQ(pivot.localPoint->x, 1.f);
    const auto capture = [&] { return SceneTransformSelection::Capture(document, ids, false, pivot); };
    auto drag = capture();
    ASSERT_TRUE(drag);
    EXPECT_FLOAT_EQ(drag->Pivot().x, 4.f);
    SceneTransformReadModel delta;
    delta.position[0] = 2;
    drag->PreviewPivot(delta);
    EXPECT_FLOAT_EQ(drag->Pivot().x, 6.f);
    EXPECT_TRUE(drag->Edits().empty());
    drag->ResetPreview();
    EXPECT_FLOAT_EQ(drag->Pivot().x, 4.f);
    EXPECT_FALSE(document.Snapshot().dirty);
    EXPECT_FALSE(journal.CanUndo());
    ASSERT_TRUE(drag->Preview(delta));
    ASSERT_TRUE(transaction.SetTransforms(drag->Edits()));
    ExpectX(document, 2, 5, 12);
    drag = capture();
    ASSERT_TRUE(drag);
    EXPECT_FLOAT_EQ(drag->Pivot().x, 6.f);
    journal.Undo();
    drag = capture();
    ASSERT_TRUE(drag);
    EXPECT_FLOAT_EQ(drag->Pivot().x, 4.f);
    delta = {};
    delta.rotation = {0, 0, 1, 0};
    ASSERT_TRUE(drag->Preview(delta));
    ASSERT_TRUE(transaction.SetTransforms(drag->Edits()));
    ExpectX(document, 8, 5, 12);
    drag = capture();
    ASSERT_TRUE(drag);
    EXPECT_FLOAT_EQ(drag->Pivot().x, 4.f);
    journal.Undo();
    ExpectX(document, 0, 3, 12);
    EXPECT_FALSE(journal.CanUndo());
}

TEST_F(SceneLayoutTests, GroupRotationAndScaleUseTheMeanOfRootOrigins)
{
    using namespace SagaEditor;
    const SelectableId ids[]{roots[0].id, roots[2].id};
    auto drag = SceneTransformSelection::Capture(document, ids, false);
    ASSERT_TRUE(drag);
    SceneTransformReadModel delta;
    delta.rotation = {0, 0, 1, 0};
    ASSERT_TRUE(drag->Preview(delta));
    ASSERT_TRUE(transaction.SetTransforms(drag->Edits()));
    ExpectX(document, 12, 3, 0);
    EXPECT_NEAR(std::abs(document.FindEntity("a")->transform->rotation[2]), 1, 1.e-5);
    journal.Undo();
    ExpectX(document, 0, 3, 12);
    delta = {};
    delta.scale[0] = 2;
    ASSERT_TRUE(drag->Preview(delta));
    ASSERT_TRUE(transaction.SetTransforms(drag->Edits()));
    ExpectX(document, -6, 3, 18);
    EXPECT_DOUBLE_EQ(document.FindEntity("c")->transform->scale[0], 2);
    journal.Undo();
    ExpectX(document, 0, 3, 12);
    journal.Redo();
    ExpectX(document, -6, 3, 18);
    (void)document.Save();
    SceneDocument reopened(path);
    ASSERT_TRUE(reopened.Load());
    ExpectX(reopened, -6, 3, 18);
    EXPECT_DOUBLE_EQ(reopened.FindEntity("a")->transform->scale[0], 2);
}

TEST_F(SceneLayoutTests, PreviewIncludesDescendantsButCommitsOnlyIndependentRoots)
{
    using namespace SagaEditor;
    ASSERT_TRUE(transaction.SetParent("c", std::string("a")));
    const SelectableId ids[]{roots[2].id, roots[1].id, roots[0].id};
    const auto child = document.FindEntity("c")->transform->position;
    auto drag = SceneTransformSelection::Capture(document, ids, false);
    ASSERT_TRUE(drag);
    EXPECT_FLOAT_EQ(drag->Pivot().x, 1.5f);
    SceneTransformReadModel delta;
    delta.position[0] = 4;
    ASSERT_TRUE(drag->Preview(delta));
    EditorRenderSceneSnapshot snapshot;
    for (const auto* id : {"a", "b", "c", "outside"})
    {
        EditorRenderEntitySnapshot entity;
        entity.sceneEntityId = id;
        snapshot.entities.push_back(entity);
    }
    drag->ApplyPreview(snapshot);
    EXPECT_FLOAT_EQ(snapshot.entities[2].worldTransform.position.x, 4);
    EXPECT_FLOAT_EQ(snapshot.entities[3].worldTransform.position.x, 0);
    ASSERT_EQ(drag->Edits().size(), 2u);
    ASSERT_TRUE(transaction.SetTransforms(drag->Edits()));
    EXPECT_EQ(document.FindEntity("c")->transform->position, child);
    EXPECT_DOUBLE_EQ(document.FindEntity("a")->transform->position[0], 4);
}

TEST_F(SceneLayoutTests, LocalAxisFollowsPrimaryAndUnrepresentableScaleClearsPreview)
{
    using namespace SagaEditor;
    auto local = *document.FindEntity("a")->transform;
    local.rotation = {0, 0, 0.3826834323650898, 0.9238795325112867};
    ASSERT_TRUE(transaction.SetTransform("a", local));
    const SelectableId ids[]{roots[0].id, roots[1].id};
    auto drag = SceneTransformSelection::Capture(document, ids, true);
    ASSERT_TRUE(drag);
    SceneTransformReadModel delta;
    delta.position[0] = 1;
    ASSERT_TRUE(drag->Preview(delta));
    ASSERT_EQ(drag->Edits().size(), 2u);
    EXPECT_NEAR(drag->Edits()[1].transform.position[0], 3.70710678, 1.e-5);
    EXPECT_NEAR(drag->Edits()[1].transform.position[1], 0.70710678, 1.e-5);
    delta = {};
    delta.scale[0] = 2;
    EXPECT_FALSE(drag->Preview(delta));
    EXPECT_TRUE(drag->Edits().empty());
    EditorRenderEntitySnapshot original;
    original.sceneEntityId = "a";
    original.worldTransform = Transform::FromPosition({2, 4, 6});
    EXPECT_EQ(drag->PreviewWorld(original), original.worldTransform);
    delta = {};
    delta.position[1] = 3;
    ASSERT_TRUE(drag->Preview(delta));
    ASSERT_EQ(drag->Edits().size(), 2u);
    ExpectX(document, 0, 3, 12);
}

TEST_F(SceneLayoutTests, EntityIndexTracksPublicationUndoRedoAndReload)
{
    const auto verify = [&]
    {
        for (const auto& entity : document.Entities())
            EXPECT_EQ(document.FindEntity(entity.entityId), &entity);
    };
    verify();
    const auto id = transaction.CreateEntity("Extra", std::nullopt,
        R"([{"type":"Transform","position":[0,0,0],"rotation":[0,0,0,1],"scale":[1,1,1]}])");
    ASSERT_TRUE(id);
    ASSERT_NE(document.FindEntity(*id), nullptr);
    verify();
    journal.Undo();
    EXPECT_EQ(document.FindEntity(*id), nullptr);
    verify();
    journal.Redo();
    EXPECT_NE(document.FindEntity(*id), nullptr);
    verify();
    (void)document.Save();
    ASSERT_TRUE(document.Reload());
    verify();
}

TEST_F(SceneLayoutTests, ChildBeforeParentResolvesThroughTheSameWorldIndex)
{
    using namespace SagaEditor;
    ASSERT_TRUE(transaction.SetParent("a", std::string("c")));
    const SelectableId ids[]{roots[0].id, roots[2].id, roots[1].id};
    const auto layout = ResolveSceneLayoutSelection(document, ids);
    ASSERT_EQ(layout.roots.size(), 2u);
    EXPECT_EQ(layout.roots.front()->entityId, "c");
    EXPECT_EQ(layout.rootByEntity.at("a"), 0u);
    EXPECT_EQ(layout.rootByEntity.at("b"), 1u);
    auto drag = SceneTransformSelection::Capture(document, ids, false);
    ASSERT_TRUE(drag);
    EXPECT_TRUE(drag->Affects("a"));
    EXPECT_FALSE(drag->Affects("outside"));
    EXPECT_FLOAT_EQ(drag->Pivot().x, 7.5f);
}

TEST_F(SceneLayoutTests, DISABLED_ProfileLargeTransformSelection)
{
    using namespace SagaEditor;
    using Json = nlohmann::json;
    using Clock = std::chrono::steady_clock;
    constexpr int meshCount = 10000, selectedCount = 100, samples = 120;
    const auto measure = [&](const char* name, auto&& task)
    {
        const auto start = Clock::now();
        task();
        const auto elapsed = std::chrono::duration_cast<std::chrono::microseconds>(
            Clock::now() - start).count();
        RecordProperty(name, std::to_string(elapsed));
        std::cout << name << " = " << elapsed << " us\n";
    };
    Json input = {{"schemaVersion", 2}, {"sceneId", "large"}, {"entities", Json::array()}};
    std::vector<SelectableId> ids;
    for (int i = 0; i < meshCount; ++i)
    {
        const auto id = "entity-" + std::to_string(i);
        if (i % (meshCount / selectedCount) == 0) ids.push_back(SceneSelectionId("large", id));
        input["entities"].push_back({
            {"entityId", id}, {"name", id},
            {"components", Json::array({
                Json{{"type", "Transform"}, {"position", {i, 0, 0}},
                     {"rotation", {0, 0, 0, 1}}, {"scale", {1, 1, 1}}},
                Json{{"type", "MeshRenderer"}, {"meshAssetId", "mesh"}, {"materialAssetId", "material"}}
            })}
        });
    }
    Json copy;
    std::string bytes;
    measure("json_copy_us", [&] { copy = input; });
    measure("json_dump_us", [&] { bytes = copy.dump(2) + "\n"; });
    copy = nullptr;
    measure("json_parse_us", [&] { copy = Json::parse(bytes); });
    ASSERT_EQ(copy, input);
    RecordProperty("serialized_bytes", std::to_string(bytes.size()));
    std::cout << "serialized_bytes = " << bytes.size() << '\n';
    std::ofstream(path, std::ios::binary) << bytes;
    input = nullptr;
    copy = nullptr;
    SceneDocument scene(path);
    bool ok = false;
    measure("load_validate_read_us", [&] { ok = scene.Load(); });
    ASSERT_TRUE(ok);
    SceneLayoutSelection selection;
    measure("resolve_us", [&] { selection = ResolveSceneLayoutSelection(scene, ids); });
    ASSERT_EQ(selection.roots.size(), static_cast<std::size_t>(selectedCount));
    selection = {};
    EditorRenderSceneSnapshotResult built;
    measure("snapshot_us", [&] { built = BuildEditorRenderSceneSnapshot(scene); });
    ASSERT_TRUE(built.Succeeded());
    ASSERT_EQ(built.snapshot.entities.size(), static_cast<std::size_t>(meshCount));
    std::optional<SceneTransformSelection> drag;
    measure("capture_us", [&] { drag = SceneTransformSelection::Capture(scene, ids, false); });
    ASSERT_TRUE(drag);
    std::vector<std::size_t> indices;
    const auto& meshes = built.snapshot.entities;
    measure("preview_index_us", [&]
    {
        for (std::size_t i = 0; i < meshes.size(); ++i)
            if (drag->Affects(meshes[i].sceneEntityId)) indices.push_back(i);
    });
    ASSERT_EQ(indices.size(), static_cast<std::size_t>(selectedCount));
    SceneTransformReadModel delta;
    double checksum = 0;
    measure("preview_120_us", [&]
    {
        for (int step = 1; step <= samples; ++step)
        {
            delta.position[1] = step;
            if (!drag->Preview(delta)) { ok = false; return; }
            for (const auto i : indices)
                checksum += drag->PreviewWorld(meshes[i]).position.y;
        }
    });
    ASSERT_TRUE(ok);
    EXPECT_DOUBLE_EQ(checksum, selectedCount * samples * (samples + 1) / 2.0);
    const auto storage = indices.capacity() * sizeof(std::size_t) +
        drag->Edits().capacity() * sizeof(SceneTransformEdit);
    // Two vector capacities only. Excludes string allocations, DOMs and render resources.
    RecordProperty("index_and_edit_buffer_bytes", std::to_string(storage));
    std::cout << "index_and_edit_buffer_bytes = " << storage << '\n';
    EXPECT_FALSE(scene.CanUndo());
    measure("commit_validate_publish_us", [&] { ok = scene.SetTransforms(drag->Edits()); });
    ASSERT_TRUE(ok);
    measure("undo_reparse_us", [&] { ok = scene.Undo(); });
    ASSERT_TRUE(ok);
    EXPECT_FALSE(scene.CanUndo());
}

TEST_F(SceneLayoutTests, HundredRootsMoveTogetherAndUndoTogether)
{
    using namespace SagaEditor;
    std::vector<SelectableId> ids;
    {
        std::ofstream file(path);
        file << R"({"schemaVersion":2,"sceneId":"many","entities":[)";
        for (int i = 0; i < 100; ++i)
        {
            const auto id = "item" + std::to_string(i);
            if (i) file << ',';
            file << R"({"entityId":")" << id << R"(","name":")" << id
                 << R"(","components":[{"type":"Transform","position":[)" << i
                 << R"(,0,0],"rotation":[0,0,0,1],"scale":[1,1,1]}]})";
            ids.push_back(SceneSelectionId("many", id));
        }
        file << "]}";
    }
    SceneDocument many(path);
    ASSERT_TRUE(many.Load());
    UndoRedoStack history;
    SceneDocumentTransaction edit(many, history);
    auto drag = SceneTransformSelection::Capture(many, ids, false);
    ASSERT_TRUE(drag);
    SceneTransformReadModel delta;
    delta.position[0] = 2;
    ASSERT_TRUE(drag->Preview(delta));
    ASSERT_EQ(drag->Edits().size(), 100u);
    ASSERT_TRUE(edit.SetTransforms(drag->Edits()));
    const auto verify = [&](int offset)
    {
        for (int i = 0; i < 100; ++i)
        {
            const auto* entity = many.FindEntity("item" + std::to_string(i));
            ASSERT_TRUE(entity && entity->transform);
            EXPECT_DOUBLE_EQ(entity->transform->position[0], i + offset);
        }
    };
    verify(2);
    history.Undo();
    verify(0);
    EXPECT_FALSE(history.CanUndo());
    history.Redo();
    verify(2);
}

TEST_F(SceneLayoutTests, GroundDropPublishesOnceAndRejectsAStaleSelection)
{
    const GizmoVertexSource ground[] = {GroundAt(-5, 90)};
    EXPECT_FALSE(transaction.DropToGround(roots, ground, 3.99f));
    EXPECT_FALSE(journal.CanUndo());
    ASSERT_TRUE(transaction.DropToGround(roots, ground, 4.f));
    EXPECT_EQ(journal.GetUndoLabel(), "Drop to Ground");
    for (const auto* id : {"a", "b", "c"})
        EXPECT_DOUBLE_EQ(document.FindEntity(id)->transform->position[1], -4.0);
    ExpectX(document, 0, 3, 12);
    EXPECT_FALSE(transaction.DropToGround(roots, ground, 10.f));
    journal.Undo();
    EXPECT_FALSE(journal.CanUndo());
    for (const auto* id : {"a", "b", "c"})
        EXPECT_DOUBLE_EQ(document.FindEntity(id)->transform->position[1], 0.0);
    journal.Redo();
    EXPECT_DOUBLE_EQ(document.FindEntity("b")->transform->position[1], -4.0);
}

TEST_F(SceneLayoutTests, GroundDropRejectsRestingCrossedAndPlanarObjects)
{
    const GizmoVertexSource resting[] = {GroundAt(-1, 90)};
    const GizmoVertexSource crossed[] = {GroundAt(-4, 91), GroundAt(0, 92)};
    EXPECT_FALSE(transaction.DropToGround({roots, 1}, resting, 10.f));
    EXPECT_FALSE(transaction.DropToGround({roots, 1}, crossed, 10.f));
    EXPECT_FALSE(journal.CanUndo());
    ASSERT_TRUE(transaction.SetDimension(SagaEditor::SceneDimension::TwoD));
    EXPECT_FALSE(transaction.DropToGround({roots, 1}, {crossed, 1}, 10.f));
    journal.Undo();
    EXPECT_FALSE(journal.CanUndo());
}

TEST_F(SceneLayoutTests, AlignUndoRedoAndReopen)
{
    ASSERT_TRUE(transaction.AlignSelection(roots, GizmoLayoutAxis::X,
                                           GizmoAlignment::Maximum, roots[1].id));
    ExpectX(document, 4, 3, 2);
    EXPECT_EQ(journal.GetUndoLabel(), "Align Selection");
    journal.Undo();
    ExpectX(document, 0, 3, 12);
    EXPECT_FALSE(journal.CanUndo());
    journal.Redo();
    ExpectX(document, 4, 3, 2);
    (void)document.Save();
    EXPECT_FALSE(document.Snapshot().dirty);
    SagaEditor::SceneDocument reopened(path);
    ASSERT_TRUE(reopened.Load());
    ExpectX(reopened, 4, 3, 2);
}

TEST_F(SceneLayoutTests, DistributionKeepsExtremesAndUsesMeshWidth)
{
    ASSERT_TRUE(transaction.DistributeSelection(roots, GizmoLayoutAxis::X,
                                                GizmoDistribution::EqualGaps));
    ExpectX(document, 0, 5, 12);
    EXPECT_EQ(journal.GetUndoLabel(), "Distribute Selection");
    journal.Undo();
    ExpectX(document, 0, 3, 12);
    ASSERT_TRUE(transaction.DistributeSelection(roots, GizmoLayoutAxis::X,
                                                GizmoDistribution::EqualCenters));
    ExpectX(document, 0, 6, 12);
}

TEST_F(SceneLayoutTests, NoOpStaleAndMissingRootsLeaveHistoryAlone)
{
    const auto align = [&](GizmoLayoutAxis axis)
    {
        return transaction.AlignSelection(roots, axis, GizmoAlignment::Center, roots[0].id);
    };
    EXPECT_FALSE(align(GizmoLayoutAxis::Y));
    roots[2].local.position[0] = 13;
    EXPECT_FALSE(align(GizmoLayoutAxis::X));
    roots[2].local.position[0] = 12;
    roots[2].id = SagaEditor::SceneSelectionId("main", "missing");
    EXPECT_FALSE(align(GizmoLayoutAxis::X));
    EXPECT_FALSE(document.Snapshot().dirty);
    EXPECT_FALSE(journal.CanUndo());
    ExpectX(document, 0, 3, 12);
}

TEST_F(SceneLayoutTests, InvalidBatchCannotPublishAPartialChange)
{
    SagaEditor::ScenePositionEdit edits[] = {{"a", {4, 0, 0}}, {"missing", {1, 0, 0}}};
    EXPECT_FALSE(document.SetPositions(edits));
    edits[1].entityId = "a";
    EXPECT_FALSE(document.SetPositions(edits));
    edits[1].entityId = "b";
    edits[1].position[0] = std::numeric_limits<double>::infinity();
    EXPECT_FALSE(document.SetPositions(edits));
    EXPECT_FALSE(document.CanUndo());
    EXPECT_FALSE(document.Snapshot().dirty);
    ExpectX(document, 0, 3, 12);
}

TEST(SceneLayoutGeometryTests, InstancesShareThePickingGeometry)
{
    const SagaEditor::ViewportPickMesh mesh(
        std::vector<Vec3>{kDropBox[0], kDropBox[1], kDropBox[2]}, {0, 1, 2});
    const GizmoVertexSource first{mesh.Positions(), mesh.Indices(), Transform{}, 1u};
    const GizmoVertexSource second{mesh.Positions(), mesh.Indices(), Transform{}, 2u};
    ASSERT_EQ(first.positions.size(), 3u);
    ASSERT_EQ(first.indices.size(), 3u);
    EXPECT_EQ(first.positions.data(), second.positions.data());
    EXPECT_EQ(first.indices.data(), second.indices.data());
    EXPECT_EQ(first.indices[2], 2u);
}

TEST_F(SceneLayoutTests, LayoutUsesTopmostSelectedRootAndIncludesUnselectedChildren)
{
    ASSERT_TRUE(transaction.SetParent("c", std::string("a")));
    const SagaEditor::SelectableId picked[] = {roots[2].id, roots[1].id, roots[0].id};
    const auto family = SagaEditor::ResolveSceneLayoutSelection(document, picked);
    ASSERT_EQ(family.roots.size(), 2u);
    EXPECT_EQ(family.roots[0]->entityId, "a");
    EXPECT_EQ(family.roots[1]->entityId, "b");
    EXPECT_EQ(family.rootByEntity.at("c"), 0u);

    const SagaEditor::SelectableId parents[] = {roots[1].id, roots[0].id};
    const auto indirect = SagaEditor::ResolveSceneLayoutSelection(document, parents);
    ASSERT_EQ(indirect.roots.size(), 2u);
    EXPECT_EQ(indirect.rootByEntity.at("c"), 1u);
    const SagaEditor::SelectableId stale[] = {roots[0].id, SagaEditor::kInvalidSelectableId};
    EXPECT_TRUE(SagaEditor::ResolveSceneLayoutSelection(document, stale).roots.empty());
}

TEST_F(SceneLayoutTests, NeverMoveAChildTwice)
{
    ASSERT_TRUE(transaction.SetParent("c", std::string("a")));
    EXPECT_FALSE(transaction.AlignSelection(roots, GizmoLayoutAxis::X,
                                            GizmoAlignment::Center, roots[1].id));
    ExpectX(document, 0, 3, 12);
    journal.Undo();
    EXPECT_FALSE(document.FindEntity("c")->parentEntityId);
    EXPECT_FALSE(journal.CanUndo());
}

TEST(TransformGizmoTests, AlignmentUsesMeshExtentsAndKeepsReferenceAndInputOrder)
{
    const auto a = LayoutBox(10, 2, 2);
    const auto b = LayoutBox(20, 9, 1);
    const GizmoSelectionRoot roots[] = {LayoutRoot(b, 9), LayoutRoot(a, 2)};
    for (auto kind : {GizmoAlignment::Minimum, GizmoAlignment::Center, GizmoAlignment::Maximum})
    {
        const auto edits = AlignSelection(roots, GizmoLayoutAxis::X, kind, 10);
        ASSERT_TRUE(edits);
        ASSERT_EQ(edits->size(), 2u);
        EXPECT_EQ((*edits)[0].id, 20u);
        EXPECT_EQ((*edits)[1].id, 10u);
        const double expected = kind == GizmoAlignment::Minimum ? 1.0 :
                                (kind == GizmoAlignment::Center ? 2.0 : 3.0);
        EXPECT_DOUBLE_EQ((*edits)[0].local.position[0], expected);
        EXPECT_EQ((*edits)[1].local.position, roots[1].local.position);
    }
    EXPECT_DOUBLE_EQ(roots[0].local.position[0], 9.0);
    EXPECT_FALSE(AlignSelection(roots, GizmoLayoutAxis::X, GizmoAlignment::Center, 99));
}

TEST(TransformGizmoTests, CompoundMeshBoundsProduceOneEditPerRoot)
{
    // A child extends the first root's world bounds from [-1,1] to [-1,6].
    const GizmoVertexSource family[] = {LayoutBox(1, 0), LayoutBox(2, 5)};
    const auto other = LayoutBox(3, 10);
    const GizmoSelectionRoot roots[] = {{100, SagaEditor::SceneTransformReadModel{}, Transform{}, family}, LayoutRoot(other, 10)};
    const auto edits = AlignSelection(roots, GizmoLayoutAxis::X, GizmoAlignment::Maximum, 3);
    ASSERT_TRUE(edits);
    ASSERT_EQ(edits->size(), 2u);
    EXPECT_EQ(edits->front().id, 100u);
    EXPECT_DOUBLE_EQ(edits->front().local.position[0], 5.0);
    EXPECT_EQ(edits->back().local.position, roots[1].local.position);
}

TEST(TransformGizmoTests, EqualGapsAndEqualCentersDifferForUnequalWidths)
{
    const auto a = LayoutBox(1, 0);
    const auto b = LayoutBox(2, 3, 2);
    const auto c = LayoutBox(3, 12, 3);
    const GizmoSelectionRoot roots[] = {LayoutRoot(c, 12), LayoutRoot(a, 0), LayoutRoot(b, 3)};
    const auto gaps = DistributeSelection(roots, GizmoLayoutAxis::X, GizmoDistribution::EqualGaps);
    const auto centers = DistributeSelection(roots, GizmoLayoutAxis::X, GizmoDistribution::EqualCenters);
    ASSERT_TRUE(gaps);
    ASSERT_TRUE(centers);
    // [-1,1], [3,7], [9,15] leave two gaps of 2.
    EXPECT_DOUBLE_EQ(gaps->back().local.position[0], 5.0);
    EXPECT_DOUBLE_EQ(centers->back().local.position[0], 6.0);
    for (std::size_t i = 0; i < 2; ++i)
    {
        EXPECT_EQ((*gaps)[i].local.position, roots[i].local.position);
        EXPECT_EQ((*centers)[i].local.position, roots[i].local.position);
    }
}

TEST(TransformGizmoTests, DistributionUsesStableIdsForTiedCenters)
{
    const auto a = LayoutBox(1, 0), b = LayoutBox(2, 5), c = LayoutBox(3, 5), d = LayoutBox(4, 12);
    const GizmoSelectionRoot roots[] = {LayoutRoot(d, 12), LayoutRoot(c, 5), LayoutRoot(a, 0), LayoutRoot(b, 5)};
    const auto edits = DistributeSelection(roots, GizmoLayoutAxis::X, GizmoDistribution::EqualCenters);
    ASSERT_TRUE(edits);
    EXPECT_DOUBLE_EQ((*edits)[1].local.position[0], 8.0);
    EXPECT_DOUBLE_EQ((*edits)[3].local.position[0], 4.0);
}

TEST(TransformGizmoTests, InsufficientGapSpaceReturnsNoPartialPreview)
{
    const auto a = LayoutBox(1, 0), b = LayoutBox(2, 2, 2), c = LayoutBox(3, 4);
    const GizmoSelectionRoot roots[] = {LayoutRoot(a, 0), LayoutRoot(b, 2), LayoutRoot(c, 4)};
    EXPECT_FALSE(DistributeSelection(roots, GizmoLayoutAxis::X, GizmoDistribution::EqualGaps));
    EXPECT_TRUE(DistributeSelection(roots, GizmoLayoutAxis::X, GizmoDistribution::EqualCenters));
    EXPECT_FALSE(DistributeSelection({roots, 2}, GizmoLayoutAxis::X, GizmoDistribution::EqualGaps));
}

TEST(TransformGizmoTests, GroupDropExcludesSelectionAndKeepsUnsupportedMembersInFormation)
{
    const auto a = LayoutBox(11, 0, 1, 5);
    const auto b = LayoutBox(12, 0, 1, 9);
    const auto c = LayoutBox(13, 30, 1, 3);
    const GizmoSelectionRoot roots[] = {LayoutRoot(a, 0, 5), LayoutRoot(b, 0, 9), LayoutRoot(c, 30, 3)};
    const GizmoVertexSource scene[] = {a, b, c, GroundAt(0)};
    const auto result = DropSelectionToGround(roots, scene, 8.f);
    ASSERT_TRUE(result);
    ASSERT_EQ(result->edits.size(), 3u);
    EXPECT_DOUBLE_EQ(result->distance, 4.0);
    EXPECT_EQ(result->groundInstance, 2u);
    EXPECT_DOUBLE_EQ(result->edits[0].local.position[1], 1.0);
    EXPECT_DOUBLE_EQ(result->edits[1].local.position[1], 5.0);
    EXPECT_DOUBLE_EQ(result->edits[2].local.position[1], -1.0);
    EXPECT_FALSE(DropSelectionToGround(roots, {scene, 3}, 8.f));
    EXPECT_FALSE(DropSelectionToGround(roots, scene, 3.9f));
}

TEST(TransformGizmoTests, GroupDropUsesEachParentInverseAndFirstContact)
{
    const auto a = LayoutBox(11, 0, 1, 5);
    const auto b = LayoutBox(12, 4, 1, 8);
    Transform parent;
    parent.position = {4, 8, 0};
    parent.rotation = SagaEngine::Math::Quat::FromAxisAngle({0,0,1}, 1.57079633f);
    parent.scale = {-2, 1, 1};
    auto transformed = b;
    transformed.world = parent;
    const GizmoSelectionRoot roots[] = {LayoutRoot(a, 0, 5), {12, SagaEditor::SceneTransformReadModel{}, parent, {&transformed, 1}}};
    const GizmoVertexSource floor[] = {GroundAt(0)};
    const auto result = DropSelectionToGround(roots, floor, 10.f);
    ASSERT_TRUE(result);
    EXPECT_DOUBLE_EQ(result->distance, 4.0);
    const auto& local = result->edits[1].local;
    const auto& p = local.position;
    const auto pivot = parent.TransformPoint({float(p[0]), float(p[1]), float(p[2])});
    EXPECT_NEAR(pivot.x, 4.f, 1.e-4f);
    EXPECT_NEAR(pivot.y, 4.f, 1.e-4f);
    EXPECT_EQ(local.rotation, roots[1].local.rotation);
    EXPECT_EQ(local.scale, roots[1].local.scale);
}

TEST(TransformGizmoTests, InvalidSelectionRejectsEveryEdit)
{
    const auto a = LayoutBox(1, 0), b = LayoutBox(2, 4);
    GizmoSelectionRoot roots[] = {LayoutRoot(a, 0), LayoutRoot(b, 4)};
    const auto align = [&] { return AlignSelection(roots, GizmoLayoutAxis::Y, GizmoAlignment::Minimum, 1); };
    ASSERT_TRUE(align());
    roots[1].id = 1;
    EXPECT_FALSE(align());
    roots[1].id = 2;
    roots[1].meshes = roots[0].meshes;
    EXPECT_FALSE(align());
    roots[1].meshes = {&b, 1};
    Transform singular;
    singular.scale = {1, 0, 1};
    roots[1].parentWorld = singular;
    EXPECT_FALSE(align());
    roots[1].parentWorld = Transform{};
    roots[1].local.position[0] = std::numeric_limits<float>::quiet_NaN();
    EXPECT_FALSE(align());
    roots[1].local = SagaEditor::SceneTransformReadModel{};
    roots[1].meshes = {};
    EXPECT_FALSE(align());
}

TEST(GizmoPlacementTests, ContactUsesTriangleSurfacesAndSkipsTheMovingInstance)
{
    using SagaEditor::SelectionTouchesMeshes;
    const Vec3 a[] = {{0,0,0}, {2,0,0}, {0,2,0}};
    const Vec3 b[] = {{2,2,0}, {1,2,0}, {2,1,0}};
    const Vec3 c[] = {{.5f,.5f,-1}, {.5f,.5f,1}, {.5f,1,0}};
    const GizmoVertexSource moving{a, kDropTriangle, {}, 1};
    const GizmoSelectionRoot roots[] = {LayoutRoot(moving, 0)};
    const GizmoVertexSource others[] = {moving, {b, kDropTriangle, {}, 2}, {c, kDropTriangle, {}, 3}};
    EXPECT_EQ(SelectionTouchesMeshes(roots, {others, 2}), false); // Overlapping boxes, disjoint faces.
    EXPECT_EQ(SelectionTouchesMeshes(roots, others), true); // A vertical triangle cuts the face.
    auto touching = others[1];
    touching.world.position.x = -1;
    EXPECT_EQ(SelectionTouchesMeshes(roots, {&touching, 1}), true);
    const std::uint32_t bad[] = {0, 1, 9};
    touching.indices = bad;
    EXPECT_FALSE(SelectionTouchesMeshes(roots, {&touching, 1}).has_value());
}

TEST(GizmoPlacementTests, WorldBoundsCoverMirrorsShearAndCollapsedAxes)
{
    const SagaEngine::Math::Aabb3 box{{-2, -1, 3}, {4, 2, 5}};
    SagaEngine::Math::AffineTransform world;
    world.position = {8, -2, 5};
    world.xAxis = {-2, 0, 1};
    world.yAxis = {1, 3, -1};
    world.zAxis = {0, 0, 0};
    const auto bounds = SagaEditor::ViewportWorldBounds(box, world);
    ASSERT_TRUE(bounds);
    const Vec3 lo{-1, -5, 1}, hi{14, 4, 10};
    for (int i = 0; i < 3; ++i)
    {
        EXPECT_LE(bounds->min[i], lo[i]);
        EXPECT_GE(bounds->max[i], hi[i]);
        EXPECT_NEAR(bounds->min[i], lo[i], 3.e-5f);
        EXPECT_NEAR(bounds->max[i], hi[i], 3.e-5f);
    }
}

TEST(GizmoPlacementTests, LargeOpposingTermsKeepBoundaryVerticesInside)
{
    const SagaEngine::Math::Aabb3 box{{-4.1f, -2.3f, 1.5f}, {3.7f, 2.8f, 4.9f}};
    SagaEngine::Math::AffineTransform world;
    world.xAxis = {-31003.93f, 4.2f, 3.2f};
    world.yAxis = {9001.05f, -17.1f, 24.f};
    world.zAxis = {126.3f, 0, -731.2f};
    world.position = {-152935.3f, 27.f, 1100.f};
    const auto bounds = SagaEditor::ViewportWorldBounds(box, world);
    ASSERT_TRUE(bounds);
    for (unsigned i = 0; i < 8; ++i)
    {
        const Vec3 p{(i & 1u) ? box.max.x : box.min.x, (i & 2u) ? box.max.y : box.min.y,
                     (i & 4u) ? box.max.z : box.min.z};
        EXPECT_FLOAT_EQ(bounds->DistanceSquared(world.TransformPoint(p)), 0.f);
    }
}

TEST(GizmoPlacementTests, UnusableBoundsCannotHideSupport)
{
    using SagaEngine::Math::Aabb3;
    const auto inf = std::numeric_limits<float>::infinity();
    EXPECT_FALSE(SagaEditor::ViewportWorldBounds(Aabb3{{-1, 0, 0}, {inf, 1, 1}}, {}));
    SagaEngine::Math::AffineTransform overflow;
    overflow.xAxis.x = (std::numeric_limits<float>::max)();
    EXPECT_FALSE(SagaEditor::ViewportWorldBounds(Aabb3{{0, 0, 0}, {2, 1, 1}}, overflow));

    auto support = LayoutBox(8, 0);
    support.localBounds = Aabb3{{100, -1, -1}, {90, 1, 1}};
    EXPECT_FALSE(SagaEditor::ViewportWorldBounds(*support.localBounds, support.world));
    const auto result = DropToGround(LocalAt(6), {}, BoxAt(6), {&support, 1}, 4.f);
    ASSERT_TRUE(result);
    EXPECT_DOUBLE_EQ(result->distance, 4.0);
}

TEST(GizmoPlacementTests, DistantMeshesBeforeContactDoNotDiscardANearTarget)
{
    auto moving = BoxAt(5);
    std::vector<std::uint32_t> dense;
    for (int i = 0; i < 8; ++i)
        dense.insert(dense.end(), moving.indices.begin(), moving.indices.end());
    moving.indices = dense;
    auto farBox = LayoutBox(8, 500);
    farBox.indices = dense;
    farBox.localBounds = SagaEngine::Math::Aabb3{{-1,-1,-1}, {1,1,1}};
    EXPECT_FALSE(DropToGround(LocalAt(5), {}, moving, {&farBox, 1}, 4.f));
    const GizmoVertexSource targets[] = {farBox, GroundAt(0, 7), GroundAt(0, 2)};
    const auto result = DropToGround(LocalAt(5), {}, moving, targets, 4.f);
    ASSERT_TRUE(result);
    EXPECT_DOUBLE_EQ(result->distance, 4.0);
    EXPECT_EQ(result->groundInstance, 2u);
}

TEST(GizmoPlacementTests, CachedBoundsFollowTheFullInstanceTransform)
{
    auto support = LayoutBox(8, 0);
    support.world.xAxis = {-2, 0, 0};
    support.world.yAxis = {-1, 1, 0};
    support.world.position.x = 3.5f;
    const auto moving = BoxAt(6);
    const auto plain = DropToGround(LocalAt(6), {}, moving, {&support, 1}, 10.f);
    ASSERT_TRUE(plain);
    support.localBounds = SagaEngine::Math::Aabb3{{-1,-1,-1}, {1,1,1}};
    const auto bounded = DropToGround(LocalAt(6), {}, moving, {&support, 1}, 10.f);
    ASSERT_TRUE(bounded);
    EXPECT_DOUBLE_EQ(bounded->distance, plain->distance);
    EXPECT_EQ(bounded->groundTriangle, plain->groundTriangle);
    support.world.position.y = 12;
    EXPECT_FALSE(DropToGround(LocalAt(6), {}, moving, {&support, 1}, 10.f));
}

TEST(GizmoPlacementTests, IndexedDropKeepsWideFacesAndInclusiveContactsOnBothAxes)
{
    for (const bool useX : {false, true})
    {
        // The first moving triangle spans the search range. The remaining
        // narrow faces start before the query but end well short of it.
        std::vector<Vec3> points;
        std::vector<std::uint32_t> indices;
        const auto add = [&](float along, float across)
        {
            indices.push_back(static_cast<std::uint32_t>(points.size()));
            points.push_back(useX ? Vec3{along, 4, across} : Vec3{across, 4, along});
        };
        add(-100, -1);
        add(100, -1);
        add(100, 1);
        for (int i = 0; i < 70; ++i)
        {
            const auto x = static_cast<float>(i);
            add(x, 0);
            add(x + 0.5f, 0);
            add(x, 1);
        }
        const GizmoVertexSource moving{points, indices, Transform{}, 1u};
        std::vector<GizmoVertexSource> targets;
        for (std::uint32_t id = 2; id < 12; ++id)
        {
            auto floor = GroundAt(id == 8 ? 1.f : 0.f, id);
            floor.world.position = useX ? Vec3{110, floor.world.position.y, 0}
                                        : Vec3{0, floor.world.position.y, 110};
            targets.push_back(floor);
        }
        const auto result = DropToGround({}, Transform{}, moving, targets, 3.f);
        ASSERT_TRUE(result);
        EXPECT_EQ(result->groundInstance, 8u);
        EXPECT_NEAR(result->distance, 3.0, 1.e-6);
    }
}

TEST(GizmoPlacementTests, UnreferencedOutliersDoNotExtendSelectionBounds)
{
    const Vec3 vertices[] = {{1,0,0}, {2,0,0}, {1,1,0}, {100,0,0}};
    const GizmoVertexSource compact{vertices, kDropTriangle, Transform{}, 4u};
    const auto fixed = LayoutBox(8, 9);
    const GizmoSelectionRoot roots[] = {LayoutRoot(compact, 0), LayoutRoot(fixed, 9)};
    const auto edits = AlignSelection(roots, GizmoLayoutAxis::X, GizmoAlignment::Maximum, 8);
    ASSERT_TRUE(edits);
    EXPECT_DOUBLE_EQ(edits->front().local.position[0], 8.0);
}
