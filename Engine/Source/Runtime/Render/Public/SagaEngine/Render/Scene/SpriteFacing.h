// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "SagaEngine/Render/Scene/Camera.h"

namespace SagaEngine::Render::Scene
{
/// A sprite quad faces local +Z. Only the displayed axes change. Keep the
/// pivot, world-space size and reflections, including animation flips.
[[nodiscard]] inline Math::AffineTransform FaceSprite(
    Math::AffineTransform pose, const Camera& camera, bool upright) noexcept
{
    using Math::Vec3;
    const auto axis = [&](int row)
    {
        return Vec3{camera.view.At(row, 0), camera.view.At(row, 1), camera.view.At(row, 2)};
    };
    auto right = axis(0);
    auto up = axis(1);
    auto normal = axis(2);
    if (upright)
    {
        // Perspective rays meet at the eye. Orthographic rays are parallel.
        const auto toward = camera.projection.At(3, 3) == 0.0f ? camera.position - pose.position : normal;
        up = Vec3::Up();
        // Directly above the pivot the yaw is undefined. Use the view heading
        // or a stable world axis when looking straight down.
        auto horizontal = up.Cross(toward).TryNormalize(1.e-6f);
        if (!horizontal) horizontal = up.Cross(normal).TryNormalize(1.e-6f);
        right = horizontal.value_or(Vec3{1, 0, 0});
        normal = right.Cross(up);
    }
    const auto authored = Math::Mat3::FromQuat(pose.rotation);
    const auto size = [](Vec3 column, Vec3 direction)
    {
        return column.Dot(direction) < 0.0f ? -column.Length() : column.Length();
    };
    pose.xAxis = right * size(pose.xAxis, authored.xAxis);
    pose.yAxis = up * size(pose.yAxis, authored.yAxis);
    pose.zAxis = normal * size(pose.zAxis, authored.zAxis);
    return pose;
}
} // namespace SagaEngine::Render::Scene
