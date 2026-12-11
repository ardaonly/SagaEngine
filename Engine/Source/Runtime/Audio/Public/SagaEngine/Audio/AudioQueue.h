// SPDX-License-Identifier: MPL-2.0
/// @file AudioQueue.h
/// @brief Thread-safe queue that bridges the gameplay thread and the audio thread.
///
/// Gameplay thread pushes AudioEvents after mapping + filtering.
/// Audio thread pops them and dispatches to IAudioBackend (Wwise).
/// Lock-free would be ideal — for now we use a simple mutex queue
/// that is easy to reason about and replace later.

#pragma once

#include "SagaEngine/Audio/AudioEvent.h"

#include <cstdint>
#include <mutex>
#include <vector>

namespace SagaEngine::Audio
{

class AudioQueue
{
public:
    static constexpr std::size_t DefaultCapacity = 1024;
    /// Start an empty session and reset its overflow counter.
    void Reset(std::size_t capacity);
    [[nodiscard]] std::uint64_t DroppedEvents() const noexcept;

    /// Push a single event (gameplay thread).
    void Push(AudioEvent event);

    /// Push a whole batch (gameplay thread).
    void PushBatch(AudioEventBatch& batch);

    /// Drain all pending events into `out` (audio thread).
    /// Returns the number of events drained.
    std::uint32_t Drain(std::vector<AudioEvent>& out);

    /// Synchronized snapshot of pending events.
    [[nodiscard]] std::size_t ApproxSize() const noexcept;

    /// Drop everything (e.g. on scene change).
    void Clear();

private:
    void PushLocked(AudioEvent&& event);
    std::size_t m_capacity = DefaultCapacity;
    std::uint64_t m_dropped = 0;
    mutable std::mutex       m_mutex;
    std::vector<AudioEvent>  m_pending;
};

} // namespace SagaEngine::Audio
