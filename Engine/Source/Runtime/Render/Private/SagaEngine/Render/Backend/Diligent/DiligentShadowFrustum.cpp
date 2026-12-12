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

[[nodiscard]] bool Unproject(const Mat4& invViewProj, float x, float y, float z,
                             Vec3& out) noexcept
{
    const float* m = invViewProj.Data();
    const float wx = m[0] * x + m[4] * y + m[8]  * z + m[12];
    const float wy = m[1] * x + m[5] * y + m[9]  * z + m[13];
    const float wz = m[2] * x + m[6] * y + m[10] * z + m[14];
    const float ww = m[3] * x + m[7] * y + m[11] * z + m[15];
    if (std::fabs(ww) < 1.0e-8f || !std::isfinite(ww))
        return false;
    out = {wx / ww, wy / ww, wz / ww};
    return std::isfinite(out.x) && std::isfinite(out.y) && std::isfinite(out.z);
}

} // namespace

Mat4 BuildFixedShadowViewProjection(const Vec3& lightDirection,
                                    float orthographicExtent,
                                    float nearPlane,
                                    float farPlane) noexcept
{
    const Vec3 dir = SafeLightDirection(lightDirection);
    const Vec3 center{0.0f, 0.0f, 0.0f};
    const Vec3 eye = center - dir * (farPlane * 0.5f);
    const Mat4 view = Mat4::LookAtRH(eye, center, LightUp(dir));
    const float e = orthographicExtent;
    const Mat4 proj = Mat4::OrthoRH_ZO(-e, e, -e, e, nearPlane, farPlane);
    return proj * view;
}

CameraFittedShadowResult BuildCameraFittedShadowViewProjection(
    const CameraFittedShadowInput& input) noexcept
{
    CameraFittedShadowResult result{};

    Mat4 invViewProj;
    if (!input.cameraViewProj.InverseChecked(invViewProj))
        return result;

    std::array<Vec3, 8> corners{};
    constexpr float kNdc[4][2] = {{-1.0f, -1.0f}, {1.0f, -1.0f}, {1.0f, 1.0f}, {-1.0f, 1.0f}};
    for (int i = 0; i < 4; ++i)
    {
        if (!Unproject(invViewProj, kNdc[i][0], kNdc[i][1], 0.0f, corners[i]) ||
            !Unproject(invViewProj, kNdc[i][0], kNdc[i][1], 1.0f, corners[i + 4]))
        {
            return result;
        }
    }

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
    for (int i = 0; i < 4; ++i)
    {
        const float nearDepth = (corners[i] - input.cameraPosition).Dot(forward);
        const float farDepth = (corners[i + 4] - input.cameraPosition).Dot(forward);
        const float span = farDepth - nearDepth;
        const float t = span > 1.0e-5f
            ? std::clamp((maxDistance - nearDepth) / span, 0.0f, 1.0f)
            : 1.0f;
        corners[i + 4] = corners[i] + (corners[i + 4] - corners[i]) * t;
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

ShadowProjectionMetrics FixedShadowProjectionMetrics(float orthographicExtent,
                                                     float nearPlane,
                                                     float farPlane,
                                                     std::uint32_t resolution) noexcept
{
    ShadowProjectionMetrics metrics{};
    metrics.texelWorldSize = 2.0f * orthographicExtent /
                             static_cast<float>(std::max(resolution, 1u));
    metrics.depthRange = farPlane - nearPlane;
    return metrics;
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
