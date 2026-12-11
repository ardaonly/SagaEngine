// SPDX-License-Identifier: MPL-2.0
#include "SagaEngine/Audio/PcmMixer.h"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <stdexcept>
#include <utility>

namespace SagaEngine::Audio
{

PcmClip::PcmClip(std::vector<float> samples, std::uint32_t rate, unsigned channels)
    : m_samples(std::move(samples)), m_rate(rate), m_channels(channels) {}

std::shared_ptr<const PcmClip> PcmClip::Create(std::vector<float> samples,
    std::uint32_t rate, unsigned channels)
{
    if (!rate || (channels != 1 && channels != 2) || samples.empty() ||
        samples.size() % channels != 0 ||
        !std::all_of(samples.begin(), samples.end(), [](float s) { return std::isfinite(s); }))
        return {};
    return std::shared_ptr<const PcmClip>(new PcmClip(std::move(samples), rate, channels));
}

PcmMixer::PcmMixer(std::uint32_t outputRate, std::size_t maxVoices)
    : m_voices(maxVoices), m_rate(outputRate)
{
    if (!outputRate) throw std::invalid_argument("PCM output rate must be positive");
}

PcmVoiceId PcmMixer::Play(std::shared_ptr<const PcmClip> clip, PcmVoiceSettings settings)
{
    if (!clip || !m_nextId || !std::isfinite(settings.gain) || settings.gain < 0 ||
        !std::isfinite(settings.pan) || settings.pan < -1 || settings.pan > 1)
        return PcmVoiceId::Invalid;
    auto slot = std::find_if(m_voices.begin(), m_voices.end(),
        [](const Voice& v) { return v.id == PcmVoiceId::Invalid; });
    if (slot == m_voices.end())
    {
        slot = std::min_element(m_voices.begin(), m_voices.end(), [](const Voice& a, const Voice& b) {
            return a.priority == b.priority ? a.id < b.id : a.priority < b.priority;
        });
        if (slot == m_voices.end() || slot->priority >= settings.priority)
            return PcmVoiceId::Invalid;
    }
    Voice voice;
    voice.id = static_cast<PcmVoiceId>(m_nextId++);
    voice.priority = settings.priority;
    voice.loop = settings.loop;
    // Integer phase keeps non-integral rate ratios exact across render calls.
    voice.wholeStep = clip->m_rate / m_rate;
    voice.phaseStep = clip->m_rate % m_rate;
    const double pan = settings.pan;
    if (clip->m_channels == 1)
    {
        const double angle = (pan + 1) * std::numbers::pi / 4;
        voice.left = pan == 1 ? 0 : settings.gain * std::cos(angle);
        voice.right = settings.gain * std::sin(angle);
    }
    else
    {
        voice.left = settings.gain * std::min(1.0, 1 - pan);
        voice.right = settings.gain * std::min(1.0, 1 + pan);
    }
    voice.clip = std::move(clip);
    *slot = std::move(voice);
    return slot->id;
}

bool PcmMixer::Stop(PcmVoiceId id, std::uint32_t fadeFrames) noexcept
{
    if (id == PcmVoiceId::Invalid) return false;
    for (auto& voice : m_voices)
    {
        if (voice.id != id) continue;
        if (!fadeFrames) voice.id = PcmVoiceId::Invalid;
        else if (!voice.fadeRemaining) voice.fadeLength = voice.fadeRemaining = fadeFrames;
        return true;
    }
    return false;
}

void PcmMixer::Render(std::span<std::array<float, 2>> output) noexcept
{
    for (auto& frame : output)
    {
        double left = 0, right = 0;
        for (auto& v : m_voices)
        {
            if (v.id == PcmVoiceId::Invalid) continue;
            const auto& clip = *v.clip;
            const auto length = clip.Frames();
            const auto index = v.index;
            const auto next = index + 1 < length ? index + 1 : (v.loop ? 0 : index);
            const double fraction = static_cast<double>(v.phase) / m_rate;
            const auto sample = [&](unsigned channel) {
                return std::lerp(static_cast<double>(clip.m_samples[index * clip.m_channels + channel]),
                                 static_cast<double>(clip.m_samples[next * clip.m_channels + channel]), fraction);
            };
            const double fade = v.fadeRemaining ? static_cast<double>(v.fadeRemaining) / v.fadeLength : 1;
            const double first = sample(0);
            left += first * v.left * fade;
            right += (clip.m_channels == 1 ? first : sample(1)) * v.right * fade;
            if (v.fadeRemaining && --v.fadeRemaining == 0)
                v.id = PcmVoiceId::Invalid;
            auto phase = static_cast<std::uint64_t>(v.phase) + v.phaseStep;
            std::uint64_t advance = v.wholeStep;
            if (phase >= m_rate)
            {
                phase -= m_rate;
                ++advance;
            }
            v.phase = static_cast<std::uint32_t>(phase);
            const auto position = static_cast<std::uint64_t>(index) + advance;
            if (position < length) v.index = static_cast<std::size_t>(position);
            else if (v.loop) v.index = static_cast<std::size_t>(position % length);
            else v.id = PcmVoiceId::Invalid;
        }
        frame = {static_cast<float>(std::clamp(left, -1.0, 1.0)),
                 static_cast<float>(std::clamp(right, -1.0, 1.0))};
    }
}

} // namespace SagaEngine::Audio
