// SPDX-License-Identifier: MPL-2.0
/// @file AudioQueue.cpp
/// @brief Thread-safe audio event queue — gameplay thread → audio thread.

#include "SagaEngine/Audio/AudioQueue.h"

#include <algorithm>
#include <iterator>

namespace SagaEngine::Audio
{

void AudioQueue::Push(AudioEvent event)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    PushLocked(std::move(event));
}

void AudioQueue::PushLocked(AudioEvent&& event)
{
    if (m_pending.size() == m_capacity)
    {
        ++m_dropped;
        // Replace the newest event at the lowest priority. Ties keep FIFO.
        const auto victim = std::min_element(m_pending.rbegin(), m_pending.rend(),
            [](const AudioEvent& a, const AudioEvent& b) { return a.priority < b.priority; });
        if (victim == m_pending.rend() || victim->priority >= event.priority) return;
        m_pending.erase(std::prev(victim.base()));
    }
    m_pending.push_back(std::move(event));
}

void AudioQueue::PushBatch(AudioEventBatch& batch)
{
    if (batch.Empty()) return;

    std::lock_guard<std::mutex> lock(m_mutex);
    for (auto& e : batch.events)
        PushLocked(std::move(e));
    batch.Clear();
}

std::uint32_t AudioQueue::Drain(std::vector<AudioEvent>& out)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    if (m_pending.empty()) return 0;

    std::uint32_t count = static_cast<std::uint32_t>(m_pending.size());
    out.reserve(out.size() + count);
    for (auto& e : m_pending)
        out.push_back(std::move(e));
    m_pending.clear();
    return count;
}

std::size_t AudioQueue::ApproxSize() const noexcept
{
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_pending.size();
}

std::uint64_t AudioQueue::DroppedEvents() const noexcept
{
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_dropped;
}

void AudioQueue::Reset(std::size_t capacity)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    m_pending.clear();
    m_capacity = capacity;
    m_dropped = 0;
}

void AudioQueue::Clear()
{
    std::lock_guard<std::mutex> lock(m_mutex);
    m_pending.clear();
}

} // namespace SagaEngine::Audio
