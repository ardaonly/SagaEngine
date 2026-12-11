// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "SagaEngine/Audio/AudioTypes.h"

#include <array>
#include <memory>
#include <span>
#include <vector>

namespace SagaEngine::Audio
{

// Immutable interleaved mono or stereo float PCM. Rates are in Hz.
class PcmClip final
{
public:
    static std::shared_ptr<const PcmClip> Create(std::vector<float> samples,
        std::uint32_t rate, unsigned channels);
    std::size_t Frames() const noexcept { return m_samples.size() / m_channels; }

private:
    friend class PcmMixer;
    PcmClip(std::vector<float> samples, std::uint32_t rate, unsigned channels);
    std::vector<float> m_samples;
    std::uint32_t m_rate;
    unsigned m_channels;
};

struct PcmVoiceSettings
{
    float gain = 1.f;
    float pan = 0.f; // -1 left, +1 right. Mono uses equal-power panning.
    bool loop = false;
    AudioPriority priority = AudioPriority::Normal;
};

enum class PcmVoiceId : std::uint64_t { Invalid = 0 };

// Single owner: serialize Play, Stop and Render. Finished slots retain their
// clip until reuse so the render loop never releases the last clip reference.
class PcmMixer final
{
public:
    explicit PcmMixer(std::uint32_t outputRate, std::size_t maxVoices = 32);
    [[nodiscard]] PcmVoiceId Play(std::shared_ptr<const PcmClip> clip, PcmVoiceSettings settings = {});
    bool Stop(PcmVoiceId id, std::uint32_t fadeFrames = 0) noexcept;
    // Overwrites every frame, summing in stereo and clipping once at the output.
    void Render(std::span<std::array<float, 2>> output) noexcept;

private:
    struct Voice
    {
        std::shared_ptr<const PcmClip> clip;
        PcmVoiceId id = PcmVoiceId::Invalid;
        AudioPriority priority{};
        std::size_t index = 0;
        std::uint32_t phase = 0, wholeStep = 0, phaseStep = 0;
        double left = 0, right = 0;
        bool loop = false;
        std::uint32_t fadeLength = 0, fadeRemaining = 0;
    };
    std::vector<Voice> m_voices;
    std::uint32_t m_rate;
    std::uint64_t m_nextId = 1;
};

} // namespace SagaEngine::Audio
