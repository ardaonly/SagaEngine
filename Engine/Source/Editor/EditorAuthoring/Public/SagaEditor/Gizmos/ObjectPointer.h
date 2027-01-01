// SPDX-License-Identifier: MPL-2.0
/// @file ObjectPointer.h
/// @brief The corners drawn around an object in the scene while its name is
///        being picked elsewhere, so the creator sees which one it is.

#pragma once

#include "SagaEditor/Gizmos/TransformGizmo.h"
#include "SagaEditor/Viewport/ViewportCamera.h"

#include "SagaEngine/Math/Vec3.h"

#include <vector>

namespace SagaEditor
{

/// Lines, in surface pixels, that draw the four corners of a square around
/// what stands within `radius` meters of `center`. A far object still gets
/// corners large enough to see, and a near one never more than the view.
/// Nothing is drawn for an object behind the camera.
[[nodiscard]] std::vector<TransformGizmoLine> ObjectPointerOverlay(const ViewportCamera& camera,
                                                                  const SagaEngine::Math::Vec3& center,
                                                                  float radius,
                                                                  float viewportWidth,
                                                                  float viewportHeight,
                                                                  float pixelScale);

} // namespace SagaEditor
