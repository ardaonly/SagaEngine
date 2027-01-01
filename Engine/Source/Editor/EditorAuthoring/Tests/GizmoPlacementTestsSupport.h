// SPDX-License-Identifier: MPL-2.0
/// @file GizmoPlacementTestsSupport.h
/// @brief The fixtures and helpers the tests split out of GizmoPlacementTests.cpp share.

#pragma once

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

namespace GizmoPlacementTestsSupport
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

inline GizmoVertexSource GroundAt(float y, std::uint32_t token = 2)
{
    Transform world;
    world.position = {0, y, 0};
    return {kDropFloor, kDropFloorIndices, world, token};
}

inline SagaEditor::SceneTransformReadModel LocalAt(float y)
{
    auto local = SagaEditor::SceneTransformReadModel{};
    local.position[1] = y;
    return local;
}

using SagaEditor::AlignSelection;
using SagaEditor::DistributeSelection;

using SagaEditor::GizmoAlignment;
using SagaEditor::GizmoDistribution;
using SagaEditor::GizmoLayoutAxis;
using SagaEditor::GizmoSelectionRoot;

inline GizmoVertexSource LayoutBox(std::uint32_t token, float x, float halfWidth = 1.f, float y = 0.f)
{
    Transform world;
    world.position = {x, y, 0};
    world.scale = {halfWidth, 1, 1};
    return {kDropBox, kDropBoxIndices, world, token};
}

inline GizmoSelectionRoot LayoutRoot(const GizmoVertexSource& box, float x, float y = 0.f)
{
    auto local = LocalAt(y);
    local.position[0] = x;
    return {box.instance, local, Transform{}, {&box, 1}};
}

} // namespace GizmoPlacementTestsSupport
