// SPDX-License-Identifier: MPL-2.0
#include "SagaEngine/Render/Materials/TerrainTileCache.h"
#include <algorithm>
#include <iterator>
#include <stdexcept>

namespace SagaEngine::Render
{
TerrainTileCache::TerrainTileCache(Core::JobSystem& jobs, std::size_t capacity,
                                   std::size_t maxInFlight, std::uint64_t firstMeshId)
    : jobs_(jobs), capacity_(capacity), maxInFlight_(std::min(capacity,maxInFlight)),
      firstMeshId_(firstMeshId)
{
    if (!maxInFlight_) throw std::invalid_argument("Terrain cache needs room for a job");
    running_.reserve(maxInFlight_);
}

void TerrainTileCache::Reset(Math::FractalNoise field, Math::TerrainGrid layout)
{
    entries_.clear();
    field_ = field;
    layout_ = layout;
}

std::size_t TerrainTileCache::InFlight() const noexcept
{
    return static_cast<std::size_t>(std::count_if(running_.begin(),running_.end(),
        [](const auto& h) { return !h.IsComplete(); }));
}

TerrainTileCache::Result TerrainTileCache::Request(std::int64_t firstX, std::int64_t firstZ, bool wait)
{
    if (!Math::HeightField::ValidSize(layout_)) return {Status::Failed,{}};
    auto it = std::find_if(entries_.begin(),entries_.end(),[&](const Entry& e) {
        return e.x == firstX && e.z == firstZ;
    });
    if (it != entries_.end())
        entries_.splice(entries_.begin(),entries_,it);
    else
    {
        std::erase_if(running_,[](const auto& h) { return h.IsComplete(); });
        if (running_.size() >= maxInFlight_)
        {
            if (!wait) return {Status::Pending,{}};
            running_.front().Wait();
            running_.erase(running_.begin());
        }
        // All in-flight jobs have a slot. Only completed entries can be evicted.
        if (entries_.size() >= capacity_)
        {
            auto victim = std::find_if(entries_.rbegin(),entries_.rend(),
                [](const Entry& e) { return e.job.IsComplete(); });
            if (victim == entries_.rend()) return {Status::Pending,{}};
            entries_.erase(std::prev(victim.base()));
        }
        auto grid = layout_;
        grid.firstX = firstX;
        grid.firstZ = firstZ;
        const auto output = std::make_shared<Output>();
        const auto id = firstMeshId_ + scheduled_++;
        auto job = jobs_.Schedule([field=field_,grid,id,output] {
            // The shared job runner expects the callable to return normally.
            try
            {
                if (auto tile = TerrainMesh::Build(field,grid,id))
                    output->mesh = std::make_shared<TerrainMesh>(std::move(*tile));
            }
            catch (...) { output->mesh.reset(); }
        });
        running_.push_back(job);
        entries_.push_front({firstX,firstZ,job,output});
    }
    const auto& entry = entries_.front();
    if (wait) entry.job.Wait();
    // IsComplete acquires the worker's writes before the first mesh read.
    if (!entry.job.IsComplete()) return {Status::Pending,{}};
    const auto& mesh = entry.output->mesh;
    return {mesh ? Status::Ready : Status::Failed,mesh};
}
} // namespace SagaEngine::Render
