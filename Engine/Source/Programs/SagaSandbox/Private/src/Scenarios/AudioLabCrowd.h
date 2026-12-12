// SPDX-License-Identifier: MPL-2.0
#pragma once

#include <SagaEngine/Audio/AudioCrowd.h>
#include <array>
#include <cmath>
#include <span>

namespace SagaSandbox::AudioLab
{
inline SagaEngine::Audio::CrowdConfig PlazaConfig()
{
    return {"Lab_Walker", "Lab_Gathering", "Lab_Plaza"};
}

// Keep IDs stable when the population slider changes. Several moving pockets
// let a listener walk from isolated footsteps into a larger gathering.
inline void PopulatePlaza(std::span<SagaEngine::Audio::CrowdSource> sources, float time)
{
    using SagaEngine::Math::Vec3;
    constexpr std::array<Vec3, 8> centres{{
        {9,0,3}, {-12,0,-4}, {-5,0,13}, {19,0,-14},
        {-22,0,8}, {44,0,12}, {-39,0,-17}, {90,0,5}
    }};
    for (std::size_t i = 0; i < sources.size(); ++i)
    {
        const float phase = float(i) * 2.3999632f;
        const float radius = 1 + 9 * std::sqrt(float((i * 67) % 251) / 251.f);
        const float angle = phase + (0.5f + 0.25f * std::sin(phase)) * time / radius;
        const auto offset = Vec3{radius * std::cos(angle), 0, radius * std::sin(angle)};
        sources[i] = {i + 1, centres[i % centres.size()] + offset,
                      0.7f + 0.3f * std::sin(phase + 0.65f * time)};
    }
}
} // namespace SagaSandbox::AudioLab
