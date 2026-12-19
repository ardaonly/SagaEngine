// SPDX-License-Identifier: MPL-2.0
/// @file DiligentShadowFrustum.h
/// @brief Directional shadow projection fitting (pure math, no GPU types).

#pragma once

#include "SagaEngine/Math/Mat4.h"
#include "SagaEngine/Math/Vec3.h"

#include <array>
#include <cstdint>

namespace SagaEngine::Render::Backend
{

struct CameraFittedShadowInput
{
    ::SagaEngine::Math::Vec3 lightDirection{0.0f, -1.0f, 0.0f};
    ::SagaEngine::Math::Mat4 cameraViewProj = ::SagaEngine::Math::Mat4::Identity();
    ::SagaEngine::Math::Vec3 cameraPosition{0.0f, 0.0f, 0.0f};
    float         minDistance = 0.0f;   ///< View depth where the slice starts.
    float         maxDistance = 50.0f;  ///< View depth covered by the map.
    float         casterPullback = 60.0f;
    std::uint32_t resolution = 2048;
};

/// World-space size of one shadow-map texel and the depth the map spans.
/// Biases are tuned in texels and converted with these, so they keep the
/// same world size whatever box the projection uses.
struct ShadowProjectionMetrics
{
    float texelWorldSize = 0.0f; ///< Metres covered by one texel.
    float depthRange = 0.0f;     ///< Metres from the near to the far plane.
};

struct CameraFittedShadowResult
{
    ::SagaEngine::Math::Mat4 viewProj = ::SagaEngine::Math::Mat4::Identity();
    float radius = 0.0f;     ///< Half extent of the light-space box.
    ShadowProjectionMetrics metrics{};
    bool  fitted = false;    ///< False when the camera matrix was singular.
};

/// Fits a bounding sphere around the camera frustum slice [minDistance,
/// maxDistance], starting no nearer than the near plane,
/// and builds an orthographic light projection around it. The sphere keeps
/// the box size constant while the camera rotates, and the origin is snapped
/// to whole shadow-map texels so edges do not shimmer while it moves.
[[nodiscard]] CameraFittedShadowResult BuildCameraFittedShadowViewProjection(
    const CameraFittedShadowInput& input) noexcept;

/// The camera's view direction and the view depth of its near plane, read
/// from its frustum corners. Not valid for a singular matrix.
struct CameraViewAxis
{
    ::SagaEngine::Math::Vec3 forward{0.0f, 0.0f, -1.0f};
    float nearDepth = 0.0f;
    bool valid = false;
};

[[nodiscard]] CameraViewAxis ComputeCameraViewAxis(const ::SagaEngine::Math::Mat4& viewProj,
                                                   const ::SagaEngine::Math::Vec3& position) noexcept;

/// Far view depth of each of `count` cascades covering [nearDistance,
/// maxDistance]: the practical split, `lambda` of the way from even slices
/// to logarithmic ones, so near cascades are small and far ones large. The
/// last split is maxDistance. `count` is clamped to 1 to 4.
[[nodiscard]] std::array<float, 4> ComputeCascadeSplits(float nearDistance,
                                                        float maxDistance,
                                                        std::uint32_t count,
                                                        float lambda) noexcept;

struct ShadowBiasTuning
{
    float depthBiasTexels = 1.0f;    ///< Constant depth bias, in texel widths.
    float normalOffsetTexels = 1.5f; ///< Offset along the normal at grazing light.
};

struct ShadowBiasParams
{
    float depthBiasNdc = 0.0f;      ///< Subtracted from the receiver's map depth.
    float normalOffsetWorld = 0.0f; ///< Metres, scaled by (1 - N.L) in the shader.
};

/// Converts texel-based tuning into the values the shader consumes.
/// Returns zeros for degenerate metrics instead of dividing by zero.
[[nodiscard]] ShadowBiasParams ComputeShadowBiasParams(const ShadowProjectionMetrics& metrics,
                                                       const ShadowBiasTuning& tuning) noexcept;

} // namespace SagaEngine::Render::Backend
