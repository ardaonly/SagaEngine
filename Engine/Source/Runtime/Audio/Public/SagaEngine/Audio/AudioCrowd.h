// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "SagaEngine/Audio/AudioTypes.h"
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string>

namespace SagaEngine::Audio
{
class AudioEngine;

struct CrowdSource
{
    std::uint64_t id; // Stable within this crowd, independent of AudioObjectId.
    Math::Vec3 position;
    float activity = 1; // Linear amplitude in [0, 1]. Zero removes the source.
};

struct CrowdConfig
{
    // Resident spatial effects loops with virtualization enabled.
    std::string individualEvent, groupEvent, ambienceEvent;
    float individualRadius = 8, groupRadius = 30, audibleRadius = 85;
    float groupCell = 10, ambienceCell = 32;
    float hysteresis = 1;
    unsigned individuals = 6, groups = 4, ambience = 2;
};

enum class CrowdTier { Individual, Group, Ambience };

struct CrowdVoice
{
    CrowdTier tier;
    AudioPlayId play;
    Math::Vec3 position;
    float gain;
    std::size_t sources;
};

struct CrowdStats
{
    std::size_t inactive{}, outside{}, represented{}, omitted{};
    std::size_t releasing{}, rejected{}, started{};
};

// One crowd per sound family. The engine must outlive this object.
// Use on the audio control thread after updating the listener.
class AudioCrowd final
{
public:
    AudioCrowd(AudioEngine& engine, CrowdConfig config);
    ~AudioCrowd();
    AudioCrowd(const AudioCrowd&) = delete;
    AudioCrowd& operator=(const AudioCrowd&) = delete;

    // A full snapshot. Invalid configuration, duplicate active IDs or an
    // unavailable native backend return false. See Stats for budget pressure.
    [[nodiscard]] bool Update(std::span<const CrowdSource> sources, float seconds);
    void Stop();
    [[nodiscard]] CrowdStats Stats() const;
    // Active logical voices, including virtual ones. Valid until Update or Stop.
    [[nodiscard]] std::span<const CrowdVoice> Voices() const;

private:
    struct Impl;
    std::unique_ptr<Impl> m;
};
} // namespace SagaEngine::Audio
