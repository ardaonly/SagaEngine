// SPDX-License-Identifier: MPL-2.0
/// @file DiligentReflectionProbe.h
/// @brief The reflection probe: the scene and the sky drawn into a cube
///        from one point, then filtered like the sky's maps so lit surfaces
///        can reflect the room around them.

#pragma once

#include "SagaEngine/Render/Backend/Diligent/DiligentScenePasses.h"

#include <cstdint>
#include <vector>

namespace SagaEngine::Render::Backend
{

/// Where the probe sees from and how far.
struct ProbeCaptureView
{
    ::SagaEngine::Math::Vec3 position{0.0f, 0.0f, 0.0f};
    float nearDistance = 0.05f;
    float farDistance = 1000.0f;
};

/// The camera that draws face `face` (+X -X +Y -Y +Z -Z) of a cube seen
/// from `view.position`. Its view is mirrored, so texel (u, v) of the face
/// shows the direction the cube is read with.
[[nodiscard]] Scene::Camera ProbeFaceCamera(const ProbeCaptureView& view, std::uint16_t face);

/// Makes the probe match this view's ReflectionProbeData: keeps the view's
/// probeDrawItems when it gives them, and draws the probe again when its
/// revision, place, the sky or the size changed. Afterwards the scene reads
/// the probe when it is on and drawn. Returns whether it drew, which leaves
/// the context's render targets unbound and the frame constants holding a
/// face's camera, so the caller writes its own afterwards.
bool PrepareReflectionProbe(DiligentBackendState& impl,
                            Diligent::IDeviceContext* ctx,
                            const Scene::RenderView& view,
                            const Scene::RenderLightingData& lighting,
                            std::uint64_t frameSerial);

} // namespace SagaEngine::Render::Backend
