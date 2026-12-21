// SPDX-License-Identifier: MPL-2.0
/// @file RangeRing.h
/// @brief The ring a distance setting draws around its object in the scene,
///        with its value on a label, as the editor design shows it.

#pragma once

#include "SagaEditor/Gizmos/TransformGizmo.h"
#include "SagaEditor/Viewport/ViewportCamera.h"

#include "SagaEngine/Math/Vec3.h"

#include <string>
#include <vector>

namespace SagaEditor
{

/// "3.0 m": one decimal, the way the ring's label reads.
[[nodiscard]] std::string RangeRingLabel(float meters);

/// Lines that draw a ring of `meters` around `center` and a label with the
/// value at the ring's front, in surface pixels. A 3D scene lays the ring on
/// the ground (around the up axis); a 2D scene, seen from the front, draws it
/// around the object on the screen's plane. Parts behind the camera are left
/// out; nothing is drawn for a ring of no size.
[[nodiscard]] std::vector<TransformGizmoLine> RangeRingOverlay(const ViewportCamera& camera,
                                                              const SagaEngine::Math::Vec3& center,
                                                              float meters,
                                                              bool twoDimensional,
                                                              float viewportWidth,
                                                              float viewportHeight,
                                                              float pixelScale);

} // namespace SagaEditor
