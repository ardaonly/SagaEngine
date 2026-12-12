// SPDX-License-Identifier: MPL-2.0
#pragma once
#include <SagaEngine/Audio/AudioGeometry.h>
#include <array>

namespace SagaSandbox::AudioLab
{
inline SagaEngine::Audio::AudioShape MakeShape(int kind, float radius)
{
    using namespace SagaEngine::Math;
    switch (kind)
    {
    case 2: return Sphere3{{5, 0, 0}, radius};
    case 3: return Aabb3{{-12, -3, -radius}, {12, 3, radius}};
    case 4:
        return Obb3{{}, {12, 3, radius}, {Vec3{0.8f, 0, 0.6f}, Vec3::Up(), Vec3{-0.6f, 0, 0.8f}}};
    case 5: return Capsule3{{{-16, 0, 5}, {16, 0, -5}}, radius};
    default:
        const std::array<Vec3, 5> river{{{-28,0,4}, {-15,0,-6}, {0,0,1}, {12,0,7}, {28,0,-4}}};
        const std::array<Vec3, 5> shore{{{-15,0,-2}, {-5,0,-9}, {12,0,-6}, {14,0,6}, {-7,0,9}}};
        auto curve = Spline3::FromCatmullRom(kind == 0 ? river : shore, kind == 1);
        if (!curve) return SagaEngine::Audio::AudioSpline{};
        return SagaEngine::Audio::AudioSpline{std::make_shared<const Spline3>(std::move(*curve)), radius};
    }
}
} // namespace SagaSandbox::AudioLab
