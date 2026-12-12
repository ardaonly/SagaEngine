// SPDX-License-Identifier: MPL-2.0
#pragma once
#include "SagaEngine/Audio/AudioTypes.h"
#include "SagaEngine/Math/ShapeProjection3.h"

namespace SagaEngine::Audio
{
using AudioSpline = Math::SplineTube3;
using AudioShape = Math::SpatialShape3;
using EmitterSample = Math::ShapeProjection3;

// Allocation-free. An invalid shape or degenerate orientation returns nullopt.
// Only pass a previous sample from the same shape.
[[nodiscard]] std::optional<EmitterSample> ProjectEmitter(
    const AudioShape& shape, Math::Vec3 listener, const AudioTransform& pose = {},
    const EmitterSample* previous = nullptr) noexcept;
} // namespace SagaEngine::Audio
