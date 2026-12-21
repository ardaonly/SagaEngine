// SPDX-License-Identifier: MPL-2.0
/// @file PlacementMarker.h
/// @brief The mark that follows the pointer while a Kit part is being
///        placed: where it will stand and which way it will face.

#pragma once

#include "SagaEditor/Gizmos/TransformGizmo.h"
#include "SagaEditor/Viewport/ViewportCamera.h"

#include "SagaEngine/Math/Vec3.h"

#include <vector>

namespace SagaEditor
{

/// The way a part placed with `turnDegrees` faces, as a unit direction. In
/// 3D the turn goes around the up axis, from the forward axis (0, 0, -1),
/// and a positive turn goes left. In 2D, seen from the front, the turn goes
/// around the axis out of the screen, from the right (1, 0, 0).
[[nodiscard]] SagaEngine::Math::Vec3 PlacementFacing(float turnDegrees, bool twoDimensional);

/// Lines, in surface pixels, that mark a part about to be placed at `at`: a
/// square of `footprint` meters on the ground in 3D, or on the screen's
/// plane in 2D, turned with the part, and an arrow the way it will face.
/// Parts behind the camera are left out.
[[nodiscard]] std::vector<TransformGizmoLine> PlacementMarkerOverlay(const ViewportCamera& camera,
                                                                    const SagaEngine::Math::Vec3& at,
                                                                    float turnDegrees,
                                                                    bool twoDimensional,
                                                                    float footprint,
                                                                    float viewportWidth,
                                                                    float viewportHeight,
                                                                    float pixelScale);

} // namespace SagaEditor
