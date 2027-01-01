// SPDX-License-Identifier: MPL-2.0
#include "SagaEditor/Gizmos/GizmoPlacement.h"
#include "GizmoPlacementTestsSupport.h"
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
using namespace GizmoPlacementTestsSupport;

namespace
{
constexpr std::uint32_t kDropTriangle[] = {0, 1, 2};

GizmoVertexSource BoxAt(float y)
{
    Transform world;
    world.position = {0, y, 0};
    return {kDropBox, kDropBoxIndices, world, 1u};
}

} // namespace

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
using SagaEditor::DropSelectionToGround;

} // namespace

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
