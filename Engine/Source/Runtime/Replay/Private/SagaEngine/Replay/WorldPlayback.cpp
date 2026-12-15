// SPDX-License-Identifier: MPL-2.0
#include "SagaEngine/Replay/WorldPlayback.h"

#include <algorithm>
#include <limits>
#include <utility>

namespace SagaEngine::Replay
{

PlaybackResult WorldPlayback::Open(WorldRecording recording, SimulateTick simulate, std::uint32_t maxStepsPerMove)
{
    const auto first = recording.TickAt(0);
    if (!first) return PlaybackResult::Empty;
    auto initial = recording.RestoreCheckpoint(0);
    if (!initial) return PlaybackResult::RestoreFailed;

    recording_ = std::move(recording);
    world_ = std::move(initial);
    simulate_ = std::move(simulate);
    maxSteps_ = maxStepsPerMove;
    tick_ = *first;
    checkpoint_ = 0;
    fraction_ = 0;
    mode_ = PlaybackMode::Paused;
    return PlaybackResult::Ok;
}

std::optional<std::uint32_t> WorldPlayback::Tick() const noexcept
{
    if (!world_) return std::nullopt;
    return tick_;
}

std::optional<std::uint32_t> WorldPlayback::CheckpointTick() const noexcept
{
    return recording_.TickAt(checkpoint_);
}

PlaybackResult WorldPlayback::Play()
{
    if (!world_) return PlaybackResult::Empty;
    if (mode_ == PlaybackMode::Finished)
    {
        const auto status = Stop();
        if (status != PlaybackResult::Ok) return status;
    }
    mode_ = recording_.FrameCount() == 1 ? PlaybackMode::Finished : PlaybackMode::Playing;
    return PlaybackResult::Ok;
}

void WorldPlayback::Pause() noexcept
{
    if (mode_ == PlaybackMode::Playing) mode_ = PlaybackMode::Paused;
}

PlaybackResult WorldPlayback::Stop()
{
    const auto status = SeekCheckpoint(0);
    if (status == PlaybackResult::Ok) mode_ = PlaybackMode::Paused;
    return status;
}

PlaybackResult WorldPlayback::MoveTo(std::uint32_t tick)
{
    if (!world_) return PlaybackResult::Empty;
    const auto index = recording_.CheckpointAtOrBefore(tick);
    if (!index) return PlaybackResult::OutOfRange;
    const bool same = *index == checkpoint_;
    if (!same || (simulate_ && tick != tick_))
    {
        // Forward moves in the same interval can continue from the current world.
        // Rewinds and jumps across checkpoints always start from a stored image.
        const bool resume = same && tick > tick_;
        const auto base = resume ? tick_ : *recording_.TickAt(*index);
        if (simulate_ && tick - base > maxSteps_) return PlaybackResult::StepLimitReached;
        auto draft = resume ? world_ : recording_.RestoreCheckpoint(*index);
        if (!draft) return PlaybackResult::RestoreFailed;
        if (simulate_)
        {
            for (auto current = base; current < tick; ++current)
                if (!simulate_(*draft, current + 1)) return PlaybackResult::SimulationFailed;
        }
        world_ = std::move(draft);
    }
    checkpoint_ = *index;
    tick_ = tick;
    if (tick == *recording_.TickAt(recording_.FrameCount() - 1)) mode_ = PlaybackMode::Finished;
    else if (mode_ == PlaybackMode::Finished) mode_ = PlaybackMode::Paused;
    return PlaybackResult::Ok;
}

PlaybackResult WorldPlayback::Seek(std::uint32_t tick)
{
    const auto status = MoveTo(tick);
    if (status == PlaybackResult::Ok) fraction_ = 0;
    return status;
}

PlaybackResult WorldPlayback::SeekCheckpoint(std::size_t index)
{
    if (!world_) return PlaybackResult::Empty;
    const auto tick = recording_.TickAt(index);
    return tick ? Seek(*tick) : PlaybackResult::OutOfRange;
}

PlaybackResult WorldPlayback::Step(std::int32_t ticks)
{
    if (!world_) return PlaybackResult::Empty;
    const auto target = static_cast<std::int64_t>(tick_) + ticks;
    if (target < 0 || target > std::numeric_limits<std::uint32_t>::max()) return PlaybackResult::OutOfRange;
    const auto status = Seek(static_cast<std::uint32_t>(target));
    if (status == PlaybackResult::Ok) Pause();
    return status;
}

PlaybackResult WorldPlayback::AdvanceTicks(std::uint64_t ticks)
{
    if (!world_) return PlaybackResult::Empty;
    if (mode_ != PlaybackMode::Playing) return PlaybackResult::NotPlaying;
    const auto last = *recording_.TickAt(recording_.FrameCount() - 1);
    const auto delta = std::min<std::uint64_t>(ticks, last - tick_);
    const auto status = MoveTo(tick_ + static_cast<std::uint32_t>(delta));
    if (mode_ == PlaybackMode::Finished) fraction_ = 0;
    return status;
}

PlaybackResult WorldPlayback::Advance(std::chrono::nanoseconds elapsed)
{
    if (elapsed.count() < 0) return PlaybackResult::InvalidDelta;
    // Split first so even the largest duration at 1000 Hz fits in uint64_t.
    constexpr std::uint64_t billion = 1'000'000'000;
    const auto ns = static_cast<std::uint64_t>(elapsed.count());
    const auto partial = (ns % billion) * recording_.Rate() + fraction_;
    const auto ticks = (ns / billion) * recording_.Rate() + partial / billion;
    const auto status = AdvanceTicks(ticks);
    if (status == PlaybackResult::Ok && mode_ == PlaybackMode::Playing) fraction_ = partial % billion;
    return status;
}
} // namespace SagaEngine::Replay
