// SPDX-License-Identifier: MPL-2.0
/// @file DiligentShadowFrustum.cpp
/// @brief Directional shadow projection fitting.

#include "SagaEngine/Render/Backend/Diligent/DiligentShadowFrustum.h"

#include <algorithm>
#include <array>
#include <cmath>

namespace SagaEngine::Render::Backend
{

namespace
{

using ::SagaEngine::Math::Mat4;
using ::SagaEngine::Math::Vec3;

[[nodiscard]] Vec3 SafeLightDirection(const Vec3& direction) noexcept
{
    if (direction.LengthSq() < 1.0e-6f)
        return Vec3{0.5f, -1.0f, 0.25f}.Normalized();
    return direction.Normalized();
}

[[nodiscard]] Vec3 LightUp(const Vec3& direction) noexcept
{
    return std::fabs(direction.Dot(Vec3::Up())) > 0.95f ? Vec3::Back() : Vec3::Up();
}

} // namespace

CameraFittedShadowResult BuildCameraFittedShadowViewProjection(
    const CameraFittedShadowInput& input) noexcept
{
    CameraFittedShadowResult result{};

    std::array<Vec3, 8> corners{};
    if (!::SagaEngine::Math::FrustumCornersZO(input.cameraViewProj, corners))
        return result;

    // View depth along the camera's forward axis decides how far each
    // corner ray is cut, so the slice ends at maxDistance everywhere.
    Vec3 farCenter{};
    for (int i = 4; i < 8; ++i)
        farCenter += corners[i] * 0.25f;
    Vec3 forward = farCenter - input.cameraPosition;
    if (forward.LengthSq() < 1.0e-8f)
        return result;
    forward = forward.Normalized();

    const float maxDistance = std::max(input.maxDistance, 0.5f);
    const float minDistance = std::clamp(input.minDistance, 0.0f, maxDistance);
    for (int i = 0; i < 4; ++i)
    {
        const float nearDepth = (corners[i] - input.cameraPosition).Dot(forward);
        const float farDepth = (corners[i + 4] - input.cameraPosition).Dot(forward);
        const float span = farDepth - nearDepth;
        const auto at = [&](float depth) {
            const float t = span > 1.0e-5f ? std::clamp((depth - nearDepth) / span, 0.0f, 1.0f)
                                           : (depth > nearDepth ? 1.0f : 0.0f);
            return corners[i] + (corners[i + 4] - corners[i]) * t;
        };
        const Vec3 sliceNear = at(minDistance);
        corners[i + 4] = at(maxDistance);
        corners[i] = sliceNear;
    }

    Vec3 center{};
    for (const auto& corner : corners)
        center += corner * 0.125f;
    float radius = 0.0f;
    for (const auto& corner : corners)
        radius = std::max(radius, (corner - center).Length());
    // Quantise so floating error in the corners cannot change the box size.
    radius = std::ceil(radius * 16.0f) / 16.0f;
    if (!(radius > 0.0f) || !std::isfinite(radius))
        return result;

    const Vec3 dir = SafeLightDirection(input.lightDirection);
    const float pullback = std::max(input.casterPullback, 0.0f);
    const Vec3 eye = center - dir * (radius + pullback);
    const Mat4 view = Mat4::LookAtRH(eye, center, LightUp(dir));
    Mat4 proj = Mat4::OrthoRH_ZO(-radius, radius, -radius, radius,
                                 0.0f, 2.0f * radius + pullback);

    // Snap the world origin to a whole texel in light space.
    const float resolution = static_cast<float>(std::max(input.resolution, 1u));
    const Mat4 shadow = proj * view;
    const float* s = shadow.Data();
    const float originX = s[12] * resolution * 0.5f;
    const float originY = s[13] * resolution * 0.5f;
    proj.Data()[12] += (std::round(originX) - originX) * 2.0f / resolution;
    proj.Data()[13] += (std::round(originY) - originY) * 2.0f / resolution;

    result.viewProj = proj * view;
    result.radius = radius;
    result.metrics.texelWorldSize = 2.0f * radius / resolution;
    result.metrics.depthRange = 2.0f * radius + pullback;
    result.fitted = true;
    return result;
}

CameraViewAxis ComputeCameraViewAxis(const Mat4& viewProj, const Vec3& position) noexcept
{
    CameraViewAxis axis{};
    std::array<Vec3, 8> corners{};
    if (!::SagaEngine::Math::FrustumCornersZO(viewProj, corners))
        return axis;
    Vec3 farCenter{};
    for (int i = 4; i < 8; ++i)
        farCenter += corners[i] * 0.25f;
    const Vec3 forward = farCenter - position;
    if (forward.LengthSq() < 1.0e-8f)
        return axis;
    axis.forward = forward.Normalized();
    for (int i = 0; i < 4; ++i)
        axis.nearDepth += (corners[i] - position).Dot(axis.forward) * 0.25f;
    axis.valid = std::isfinite(axis.nearDepth);
    return axis;
}

std::array<float, 4> ComputeCascadeSplits(float nearDistance,
                                          float maxDistance,
                                          std::uint32_t count,
                                          float lambda) noexcept
{
    std::array<float, 4> splits{};
    const std::uint32_t n = std::clamp(count, 1u, 4u);
    const float farDepth = std::max(maxDistance, 0.5f);
    const float nearDepth = std::clamp(nearDistance, 0.01f, farDepth);
    const float weight = std::clamp(lambda, 0.0f, 1.0f);
    for (std::uint32_t i = 0; i < 4; ++i)
    {
        if (i + 1u >= n)
        {
            splits[i] = farDepth;
            continue;
        }
        const float part = static_cast<float>(i + 1u) / static_cast<float>(n);
        const float logarithmic = nearDepth * std::pow(farDepth / nearDepth, part);
        const float even = nearDepth + (farDepth - nearDepth) * part;
        splits[i] = weight * logarithmic + (1.0f - weight) * even;
    }
    return splits;
}

ShadowBiasParams ComputeShadowBiasParams(const ShadowProjectionMetrics& metrics,
                                         const ShadowBiasTuning& tuning) noexcept
{
    ShadowBiasParams params{};
    const float texel = metrics.texelWorldSize;
    if (!(texel > 0.0f) || !std::isfinite(texel))
        return params;

    params.normalOffsetWorld = std::max(tuning.normalOffsetTexels, 0.0f) * texel;
    if (metrics.depthRange > 0.0f && std::isfinite(metrics.depthRange))
        params.depthBiasNdc = std::max(tuning.depthBiasTexels, 0.0f) * texel / metrics.depthRange;
    return params;
}

} // namespace SagaEngine::Render::Backend
