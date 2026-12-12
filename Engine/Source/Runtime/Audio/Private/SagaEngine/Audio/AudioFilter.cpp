// SPDX-License-Identifier: MPL-2.0
/// @file AudioFilter.cpp
/// @brief Audio event filtering — distance cull, voice limit, dedup, cooldown.

#include "SagaEngine/Audio/AudioFilter.h"

#include <algorithm>
#include <unordered_set>

namespace SagaEngine::Audio
{

AudioFilterStats AudioFilter::Filter(AudioEventBatch& batch)
{
    AudioFilterStats stats{};
    stats.totalIn = static_cast<std::uint32_t>(batch.Size());

    std::stable_sort(batch.events.begin(), batch.events.end(),
        [](const AudioEvent& a, const AudioEvent& b) { return a.priority > b.priority; });

    std::unordered_set<std::uint64_t> acceptedKeys;
    std::unordered_map<AudioCategory, std::uint32_t> categoryCounts;
    std::vector<AudioEvent> accepted;
    accepted.reserve(batch.Size());
    for (auto& event : batch.events)
    {
        const bool critical = event.priority == AudioPriority::Critical;
        if (!critical && event.distance > m_config.cullDistance)
        {
            ++stats.culledDistance;
            continue;
        }
        const auto limit = std::find_if(m_config.categoryLimits.begin(), m_config.categoryLimits.end(),
            [&](const CategoryLimit& candidate) { return candidate.category == event.category; });
        const CategoryLimit defaults{};
        const auto& policy = limit == m_config.categoryLimits.end() ? defaults : *limit;
        if (!critical && event.dedupKey != 0)
        {
            if (acceptedKeys.contains(event.dedupKey))
            {
                ++stats.culledDedup;
                continue;
            }
            const auto last = m_cooldownTimers.find(event.dedupKey);
            if (last != m_cooldownTimers.end() && m_clockMs - last->second < policy.cooldownMs)
            {
                ++stats.culledCooldown;
                continue;
            }
        }
        auto& count = categoryCounts[event.category];
        if (accepted.size() >= m_config.globalMaxPerFrame || (!critical && count >= policy.maxPerFrame))
        {
            ++stats.culledLimit;
            continue;
        }
        if (!critical && m_config.categoryWindowMs > 0)
        {
            auto& recent = m_windows[event.category];
            while (!recent.empty() && m_clockMs - recent.front() >= m_config.categoryWindowMs)
                recent.pop_front();
            if (recent.size() >= policy.maxPerFrame)
            {
                ++stats.culledLimit;
                continue;
            }
            recent.push_back(m_clockMs);
        }
        ++count;
        if (event.dedupKey != 0)
            acceptedKeys.insert(event.dedupKey);
        accepted.push_back(std::move(event));
    }

    for (const auto key : acceptedKeys)
        m_cooldownTimers[key] = m_clockMs;
    stats.passedOut = static_cast<std::uint32_t>(accepted.size());
    batch.events = std::move(accepted);
    m_lastStats = stats;
    return stats;
}

void AudioFilter::Tick(float dtMs)
{
    m_clockMs += dtMs;

    constexpr double pruneIntervalMs = 5000.0;
    if (m_clockMs - m_lastPruneMs < pruneIntervalMs) return;

    m_lastPruneMs = m_clockMs;
    float retentionMs = CategoryLimit{}.cooldownMs;
    for (const auto& limit : m_config.categoryLimits)
        retentionMs = std::max(retentionMs, limit.cooldownMs);
    std::erase_if(m_cooldownTimers, [&](const auto& entry) {
        return m_clockMs - entry.second >= retentionMs;
    });
}

void AudioFilter::ResetCooldowns()
{
    m_windows.clear();
    m_cooldownTimers.clear();
    m_clockMs = 0.0;
    m_lastPruneMs = 0.0;
}

} // namespace SagaEngine::Audio
