// SPDX-License-Identifier: MPL-2.0
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <span>

namespace SagaEngine::Replay
{
enum class AppendStatus { Ok, OutOfOrder, LimitReached };

// Borrowed view of one ordered track. The owner must validate each new tick
// before appending and reacquire the view after changing the backing storage.
// Offset zero is the first sample. Gaps consume time without storing records.
// Tick is the record's tick member. A packed record names a function instead:
// a pointer to its member would read the tick as if it were aligned.
template<class Record, auto Tick>
class SparseTimeline
{
public:
    explicit constexpr SparseTimeline(std::span<const Record> records) noexcept : records_(records) {}

    [[nodiscard]] constexpr AppendStatus CheckAppend(std::uint32_t tick, std::uint64_t maxTicks) const noexcept
    {
        if (records_.empty()) return maxTicks ? AppendStatus::Ok : AppendStatus::LimitReached;
        if (tick <= TickOf(records_.back())) return AppendStatus::OutOfOrder;
        return tick - TickOf(records_.front()) < maxTicks ? AppendStatus::Ok : AppendStatus::LimitReached;
    }

    // As with span::operator[], index must identify a sample in this track.
    [[nodiscard]] constexpr std::uint32_t OffsetAt(std::size_t index) const noexcept
    {
        return TickOf(records_[index]) - TickOf(records_.front());
    }

    [[nodiscard]] constexpr std::uint64_t Duration() const noexcept
    {
        return records_.empty() ? 0 : std::uint64_t{OffsetAt(records_.size() - 1)} + 1;
    }

    // First sample at or after offset. A seek into a gap leaves the cursor
    // on the requested tick, with the next sample waiting for its own tick.
    [[nodiscard]] constexpr std::optional<std::size_t> LowerBound(std::uint32_t offset) const noexcept
    {
        if (offset >= Duration()) return std::nullopt;
        const auto tick = TickOf(records_.front()) + offset;
        const auto it = std::lower_bound(records_.begin(), records_.end(), tick,
            [](const Record& record, std::uint32_t target) { return TickOf(record) < target; });
        return static_cast<std::size_t>(it - records_.begin());
    }

    // Inclusive floor within the recorded interval. Never expose a future sample.
    [[nodiscard]] constexpr std::optional<std::size_t> AtOrBefore(std::uint32_t offset) const noexcept
    {
        const auto index = LowerBound(offset);
        if (!index) return std::nullopt;
        // The first sample is always at offset zero.
        return OffsetAt(*index) == offset ? *index : *index - 1;
    }

private:
    [[nodiscard]] static constexpr std::uint32_t TickOf(const Record& record) noexcept
    {
        return std::invoke(Tick, record);
    }

    std::span<const Record> records_;
};
} // namespace SagaEngine::Replay
