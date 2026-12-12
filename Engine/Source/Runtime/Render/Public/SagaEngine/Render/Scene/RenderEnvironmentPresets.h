// SPDX-License-Identifier: MPL-2.0
/// @file RenderEnvironmentPresets.h
/// @brief Ready-made environment settings for game views.
///
/// The backend keeps every environment feature off by default so editor
/// viewports and tests render exactly as before. Games opt in through a
/// preset; scenes can still override any field afterwards. Shadow cost
/// (map size, distance) is a quality setting, see RenderQualitySettings.h.

#pragma once

#include "SagaEngine/Render/Scene/RenderView.h"

namespace SagaEngine::Render::Scene
{

/// Daylight look: gradient sky with sun disk, light height fog,
/// hemisphere ambient and ACES tone mapping.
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
    env.post.exposure = 1.0f;
    return env;
}

} // namespace SagaEngine::Render::Scene
