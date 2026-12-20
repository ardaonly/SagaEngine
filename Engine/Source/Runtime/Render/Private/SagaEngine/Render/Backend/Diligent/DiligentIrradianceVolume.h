// SPDX-License-Identifier: MPL-2.0
/// @file DiligentIrradianceVolume.h
/// @brief The irradiance volume: a grid of light probes in a box, each
///        drawing the scene around it into small cube faces, from which the
///        scene's diffuse ambient light is read inside the box.

#pragma once

#include "SagaEngine/Render/Backend/Diligent/DiligentScenePasses.h"

namespace SagaEngine::Render::Backend
{

/// Makes the volume follow this view's IrradianceVolumeData: starts drawing
/// its probes again when what they see changed, draws the next few of them
/// (only in the first Submit of a frame), and swaps the finished set in.
/// Call after PrepareReflectionProbe, which keeps the probes' draw items,
/// and before the frame's shadow graph, since the probes borrow the first
/// layer of the shadow map for a sun shadow over the box.
void PrepareIrradianceVolume(DiligentBackendState& impl,
                             const Scene::RenderView& view,
                             const Scene::RenderLightingData& lighting);

/// Writes the volume's box and grid into `frame` when the scene reads it.
void FillIrradianceConstants(const DiligentBackendState& impl,
                             const Scene::RenderView& view,
                             GpuFrameConstants& frame) noexcept;

} // namespace SagaEngine::Render::Backend
