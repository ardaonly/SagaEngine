// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "SagaEngine/Audio/AudioTypes.h"
#include <miniaudio.h>
#include <algorithm>
#include <atomic>
#include <cmath>

namespace SagaEngine::Audio
{
// Single audio writer. No control lock, heap access or I/O on this path.
// Linked channels, instantaneous sample-peak attack, 80 ms release at 48 kHz.
class MasterOutput
{
    static_assert(std::atomic<float>::is_always_lock_free);
    static_assert(std::atomic<std::uint64_t>::is_always_lock_free);
    float ceiling = 0.95f, gain = 1.f;
    std::atomic<float> peak[2]{}, rms[2]{}, lowestGain{1};
    std::atomic<std::uint64_t> over{};
public:
    void Reset(float limit)
    {
        ceiling = limit;
        gain = 1;
        lowestGain = 1;
        over = 0;
        for (int c = 0; c < 2; ++c) peak[c] = rms[c] = 0;
    }

    static void Process(void* context, float* pcm, ma_uint64 count) noexcept
    {
        auto& self = *static_cast<MasterOutput*>(context);
        if (!count) return;
        float maximum[2]{}, minimum = 1;
        double energy[2]{};
        std::uint64_t overs = 0;
        for (ma_uint64 i = 0; i < count; ++i, pcm += 2)
        {
            for (int c = 0; c < 2; ++c)
            {
                if (!std::isfinite(pcm[c])) pcm[c] = 0;
                if (std::abs(pcm[c]) > 1) ++overs;
            }
            const float level = std::max(std::abs(pcm[0]), std::abs(pcm[1]));
            const float target = level > self.ceiling ? self.ceiling / level : 1.f;
            self.gain = std::min(target, self.gain + (1 - self.gain) * 0.00026038f);
            minimum = std::min(minimum, self.gain);
            for (int c = 0; c < 2; ++c)
            {
                pcm[c] = std::clamp(pcm[c] * self.gain, -self.ceiling, self.ceiling);
                maximum[c] = std::max(maximum[c], std::abs(pcm[c]));
                energy[c] += pcm[c] * pcm[c];
            }
        }
        for (int c = 0; c < 2; ++c)
        {
            self.peak[c].store(maximum[c], std::memory_order_relaxed);
            self.rms[c].store(static_cast<float>(std::sqrt(energy[c] / double(count))), std::memory_order_relaxed);
        }
        self.lowestGain.store(minimum, std::memory_order_relaxed);
        self.over.fetch_add(overs, std::memory_order_relaxed);
    }

    void Snapshot(PlaybackStats& s) const
    {
        s.peakLeft = peak[0]; s.peakRight = peak[1];
        s.rmsLeft = rms[0]; s.rmsRight = rms[1];
        s.overRangeSamples = over;
        s.gainReductionDb = -20.f * std::log10(std::max(1.e-12f, lowestGain.load()));
    }
};
} // namespace SagaEngine::Audio
