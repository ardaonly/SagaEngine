// SPDX-License-Identifier: MPL-2.0
/// @file DiligentShadowFrustum.h
/// @brief Directional shadow projection fitting (pure math, no GPU types).

#pragma once

#include "SagaEngine/Math/Mat4.h"
#include "SagaEngine/Math/Vec3.h"

#include <cstdint>

namespace SagaEngine::Render::Backend
{

/// Legacy box: fixed extent, centred on the world origin.
[[nodiscard]] ::SagaEngine::Math::Mat4 BuildFixedShadowViewProjection(
    const ::SagaEngine::Math::Vec3& lightDirection,
    float orthographicExtent,
    float nearPlane,
    float farPlane) noexcept;

struct CameraFittedShadowInput
{
    ::SagaEngine::Math::Vec3 lightDirection{0.0f, -1.0f, 0.0f};
    ::SagaEngine::Math::Mat4 cameraViewProj = ::SagaEngine::Math::Mat4::Identity();
    ::SagaEngine::Math::Vec3 cameraPosition{0.0f, 0.0f, 0.0f};
    float         maxDistance = 50.0f;  ///< View depth covered by the map.
    float         casterPullback = 60.0f;
    std::uint32_t resolution = 2048;
};

struct CameraFittedShadowResult
{
    ::SagaEngine::Math::Mat4 viewProj = ::SagaEngine::Math::Mat4::Identity();
    float radius = 0.0f;     ///< Half extent of the light-space box.
    bool  fitted = false;    ///< False when the camera matrix was singular.
};

/// Fits a bounding sphere around the camera frustum slice [near, maxDistance]
/// and builds an orthographic light projection around it. The sphere keeps
/// the box size constant while the camera rotates, and the origin is snapped
/// to whole shadow-map texels so edges do not shimmer while it moves.
[[nodiscard]] CameraFittedShadowResult BuildCameraFittedShadowViewProjection(
    const CameraFittedShadowInput& input) noexcept;

} // namespace SagaEngine::Render::Backend
