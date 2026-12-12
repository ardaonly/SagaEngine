// SPDX-License-Identifier: MPL-2.0
#include "SagaEngine/Audio/AudioGeometry.h"

namespace SagaEngine::Audio
{
std::optional<EmitterSample> ProjectEmitter(const AudioShape& shape, Math::Vec3 listener,
                                          const AudioTransform& pose, const EmitterSample* previous) noexcept
{
    return Math::ProjectToShape(shape, listener, {pose.position, pose.forward, pose.up}, previous);
}
} // namespace SagaEngine::Audio
