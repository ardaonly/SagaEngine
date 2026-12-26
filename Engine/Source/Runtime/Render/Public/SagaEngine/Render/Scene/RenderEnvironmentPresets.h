// SPDX-License-Identifier: MPL-2.0
/// @file RenderEnvironmentPresets.h
/// @brief Ready-made environment settings for game views.
///
/// The backend keeps every environment feature off by default so tests
/// render exactly what they set. The game, the editor viewport and the
/// Sandbox all start from MakeOutdoorEnvironment(), so a scene looks the
/// same in each of them; any field can still be overridden afterwards.
/// Shadow cost (map size, distance) is a quality setting, see
/// RenderQualitySettings.h.

#pragma once

#include "SagaEngine/Render/Scene/RenderView.h"

namespace SagaEngine::Render::Scene
{

/// Daylight look: gradient sky with sun disk, light height fog,
/// hemisphere ambient, a light bloom, auto exposure and ACES tone mapping.
[[nodiscard]] inline RenderEnvironmentData MakeOutdoorEnvironment() noexcept
{
    RenderEnvironmentData env{};
    env.sky.enabled = true;
    env.fog.enabled = true;
    env.fog.density = 0.008f;
    env.fog.heightFalloff = 0.06f;
    env.fog.startDistance = 15.0f;
    env.fog.maxOpacity = 0.85f;
    env.fog.color = env.sky.horizonColor;
    env.hemisphere.enabled = true;
    env.post.toneMapper = ToneMapper::Aces;
    env.post.exposureMode = ExposureMode::Auto;
    // Measured as middle grey, the scenes look darker than they were
    // authored; 1.5 EV keeps them close to the old fixed exposure of 1.
    env.post.exposureCompensation = 1.5f;
    env.post.bloomIntensity = 0.04f;
    return env;
}

/// A 2D scene: the sky as a backdrop, no fog and no tone mapping, so a
/// sprite shows exactly the colors of its picture and pixel art stays sharp
/// (without tone mapping the scene is drawn straight to the screen, with no
/// anti-aliasing that blends or shifts it between frames).
[[nodiscard]] inline RenderEnvironmentData MakeFlatEnvironment() noexcept
{
    RenderEnvironmentData env{};
    env.sky.enabled = true;
    // Seen side on, the sun's disk would sit in the backdrop.
    env.sky.sunDiskIntensity = 0.0f;
    env.hemisphere.enabled = true;
    env.post.toneMapper = ToneMapper::None;
    env.post.exposureMode = ExposureMode::Manual;
    env.post.exposure = 1.0f;
    env.post.bloomIntensity = 0.0f;
    return env;
}

/// Stand-in sun for views whose scene has no directional light, such as a
/// new scene in the editor. It is never written into the scene. Warm
/// afternoon light from the upper right, so the top, the side and the front
/// of a box each get a different shade and shadows fall back and left.
[[nodiscard]] inline DirectionalLightData MakePreviewSun() noexcept
{
    DirectionalLightData sun{};
    sun.direction = ::SagaEngine::Math::Vec3{-0.55f, -0.70f, -0.30f}.Normalized();
    sun.color = {1.0f, 0.96f, 0.88f};
    sun.intensity = 2.0f;
    return sun;
}

/// Fills `lighting` with the preview sun and turns its shadows on. Leaves
/// the lighting alone when the view already has a directional light.
inline void ApplyPreviewSunIfUnlit(RenderLightingData& lighting) noexcept
{
    if (lighting.directionalEnabled)
        return;
    lighting.directionalEnabled = true;
    lighting.shadowsEnabled = true;
    lighting.directional = MakePreviewSun();
}

} // namespace SagaEngine::Render::Scene
