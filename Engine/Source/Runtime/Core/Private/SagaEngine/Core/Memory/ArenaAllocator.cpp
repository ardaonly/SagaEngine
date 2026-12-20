// SPDX-License-Identifier: MPL-2.0
/// @file ArenaAllocator.cpp
/// @brief Chained-block arena implementation with marker / rewind.

#include "SagaEngine/Core/Memory/ArenaAllocator.h"

#include <algorithm>
#include <cstring>

namespace SagaEngine::Core {

namespace {

/// Smallest alignment the arena will honour.  Zero or one-byte
/// alignments would defeat the alignment-pad math below, so we
/// silently promote to max-align.
constexpr std::size_t kMinAlignment = alignof(std::max_align_t);

} // namespace

// ─── Construction ─────────────────────────────────────────────────────────

ArenaAllocator::ArenaAllocator(std::size_t blockBytes, std::size_t budgetBytes) noexcept
    : blockBytes_(blockBytes == 0 ? kDefaultBlockBytes : blockBytes)
    , budgetBytes_(budgetBytes)
{
    // One block never takes more than the whole budget.
    if (budgetBytes_ != 0) blockBytes_ = std::min(blockBytes_, budgetBytes_);

    // Prime the arena with one initial block so the first
    // `Allocate` is as cheap as every subsequent one.  Failure to
    // allocate the initial block leaves the arena empty; the next
    // `Allocate` will try again.
    AppendBlock(blockBytes_);
    stats_.bytesCommitted = blocks_.empty() ? 0 : blocks_.back().size;
    stats_.blockCount     = static_cast<std::uint32_t>(blocks_.size());
}

ArenaAllocator::~ArenaAllocator() noexcept = default;

// ─── Allocate ─────────────────────────────────────────────────────────────

void* ArenaAllocator::Allocate(std::size_t bytes,
                               std::size_t alignment) noexcept
{
    if (bytes == 0)
        return nullptr;

    const auto align = NormaliseAlignment(alignment);
    if (!align || bytes > SIZE_MAX - (align - 1))
    {
        ++stats_.allocationFailures;
        return nullptr;
    }
    for (std::size_t i = activeBlock_; ; ++i)
    {
        if (i == blocks_.size() && !AppendBlock(bytes + align - 1))
        {
            ++stats_.allocationFailures;
            return nullptr;
        }
        auto& block = blocks_[i];
        auto* ptr = block.data.get() + block.offset;
        const auto padding = (0u - reinterpret_cast<std::uintptr_t>(ptr)) & (align - 1);
        const auto available = block.size - block.offset;
        if (padding > available || bytes > available - padding) continue;
        activeBlock_ = static_cast<std::uint32_t>(i);
        block.offset += padding + bytes;
        stats_.bytesInUse += padding + bytes;
        stats_.bytesAllocated = std::max(stats_.bytesAllocated, stats_.bytesInUse);
        stats_.totalRequested += bytes;
        ++stats_.allocations;
        return ptr + padding;
    }
}

ArenaAllocator::Marker ArenaAllocator::Mark() const noexcept
{
    Marker marker;
    marker.blockIndex  = activeBlock_;
    marker.blockOffset = (activeBlock_ < blocks_.size())
                             ? blocks_[activeBlock_].offset
                             : 0;
    return marker;
}

void ArenaAllocator::Rewind(Marker marker) noexcept
{
    if (marker.blockIndex >= blocks_.size() || marker.blockOffset > blocks_[marker.blockIndex].offset)
    {
        // Marker is stale (e.g. arena was Shrink()ed in between).
        // Fall back to a full reset rather than silently misbehaving.
        Reset();
        return;
    }

    // Reset every block after the marker's block.  Their storage
    // stays allocated — future allocations will reuse the pages.
    for (std::size_t i = marker.blockIndex + 1; i < blocks_.size(); ++i)
    {
        blocks_[i].offset = 0;
    }

    // Trim the marker block's cursor back to where the marker was.
    blocks_[marker.blockIndex].offset = marker.blockOffset;

    // Active block becomes the marker block — the next `Allocate`
    // will retry there before touching any later blocks.
    activeBlock_ = marker.blockIndex;

    // Stats: `bytesInUse` is the sum of every block's current offset
    // so the rewind can simply recompute it from scratch.  The
    // allocation counters keep their high-water values.
    std::size_t inUse = 0;
    for (const auto& block : blocks_)
        inUse += block.offset;
    stats_.bytesInUse = inUse;
}

// ─── Reset / Shrink ───────────────────────────────────────────────────────

void ArenaAllocator::Reset() noexcept
{
    for (auto& block : blocks_)
        block.offset = 0;
    activeBlock_         = 0;
    stats_.bytesInUse    = 0;
    stats_.allocations   = 0;
    stats_.allocationFailures = 0;
    // `bytesAllocated` and `bytesCommitted` are high-water gauges —
    // they survive Reset so the operator can see worst-case usage
    // across the lifetime of the arena.
}

void ArenaAllocator::Shrink() noexcept
{
    blocks_.clear();
    activeBlock_ = 0;

    stats_.bytesInUse      = 0;
    stats_.bytesCommitted  = 0;
    stats_.blockCount      = 0;
    stats_.allocations     = 0;
    stats_.allocationFailures = 0;

    AppendBlock(blockBytes_);
    stats_.bytesCommitted = blocks_.empty() ? 0 : blocks_.back().size;
    stats_.blockCount     = static_cast<std::uint32_t>(blocks_.size());
}

// ─── AppendBlock ──────────────────────────────────────────────────────────

bool ArenaAllocator::AppendBlock(std::size_t minBytes) noexcept
{
    std::size_t size = std::max(blockBytes_, minBytes);
    if (budgetBytes_ != 0)
    {
        // The last block may be a short one, so the whole budget is usable.
        const std::size_t left = budgetBytes_ - std::min(budgetBytes_, stats_.bytesCommitted);
        if (minBytes > left) return false;
        size = std::min(size, left);
    }

    if (size > SIZE_MAX - stats_.bytesCommitted) return false;
    Block block;
    try
    {
        // `std::make_unique<T[]>` zero-initialises so the arena is
        // safe to read immediately after allocation, which keeps
        // fuzz tests deterministic and debuggers happy.
        block.data = std::make_unique<std::uint8_t[]>(size);
    }
    catch (...)
    {
        // Heap exhaustion — signal failure to the caller instead of
        // propagating, so game code stays noexcept.
        return false;
    }
    block.size   = size;
    block.offset = 0;

    try { blocks_.push_back(std::move(block)); }
    catch (...) { return false; }

    stats_.bytesCommitted += size;
    stats_.blockCount      = static_cast<std::uint32_t>(blocks_.size());
    return true;
}

// ─── NormaliseAlignment ───────────────────────────────────────────────────

std::size_t ArenaAllocator::NormaliseAlignment(std::size_t alignment) noexcept
{
    if (alignment < kMinAlignment)
        return kMinAlignment;

    // Promote non-powers-of-two up to the next power of two so the
    // `AlignUp` bit-mask stays valid.  Hot path is the fast bail-out.
    if ((alignment & (alignment - 1)) == 0)
        return alignment;

    std::size_t pow = kMinAlignment;
    if (alignment > SIZE_MAX / 2 + 1) return 0;
    while (pow < alignment)
        pow <<= 1;
    return pow;
}

} // namespace SagaEngine::Core
