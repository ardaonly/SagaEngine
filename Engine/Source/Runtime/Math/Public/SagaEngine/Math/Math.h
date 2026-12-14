// SPDX-License-Identifier: MPL-2.0
/// @file Math.h
/// @brief Umbrella include for all SagaEngine math types and helpers.
///
/// Include this header from any engine subsystem that needs Vec3, Quat,
/// Transform, scalar helpers, or engine-wide math constants.
///
/// Do NOT include glm headers directly outside the Math module — the engine
/// relies on this header as the single GLM-free public surface.
///
/// Note: `DeterministicMath.h` and `MathSimd.h` are intentionally NOT pulled
/// in here.  They are specialised paths used only by simulation and batch
/// code; pulling them into every translation unit would bloat compile times
/// and hide their opt-in semantics.

#pragma once

#include "SagaEngine/Math/MathConstants.h"
#include "SagaEngine/Math/MathScalar.h"
#include "SagaEngine/Math/Vec3.h"
#include "SagaEngine/Math/Quat.h"
#include "SagaEngine/Math/Transform.h"
#include "SagaEngine/Math/Mat3.h"
#include "SagaEngine/Math/Mat3x4.h"
#include "SagaEngine/Math/PolarDecomposition.h"
#include "SagaEngine/Math/Geometry2.h"
#include "SagaEngine/Math/Geometry3.h"
#include "SagaEngine/Math/GeometryBatch.h"
#include "SagaEngine/Math/OrientedBox.h"
#include "SagaEngine/Math/ClosestPoints.h"
#include "SagaEngine/Math/ConvexQuery.h"
#include "SagaEngine/Math/SurfaceQueries.h"
#include "SagaEngine/Math/TriangleBvh.h"
#include "SagaEngine/Math/Motion.h"
#include "SagaEngine/Math/Noise.h"
#include "SagaEngine/Math/HeightField.h"
#include "SagaEngine/Math/CubicCurve3.h"
#include "SagaEngine/Math/Spline3.h"
#include "SagaEngine/Math/ShapeProjection3.h"
#include "SagaEngine/Math/SpatialGrid3.h"
#include "SagaEngine/Math/WorldCoordinates.h"
