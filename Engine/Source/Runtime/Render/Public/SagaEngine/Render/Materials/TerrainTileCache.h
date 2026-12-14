// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "SagaEngine/Core/Threading/JobSystem.h"
#include "SagaEngine/Render/Materials/TerrainMesh.h"
#include <list>
#include <memory>
#include <vector>

namespace SagaEngine::Render
{
/// Owner-thread cache of immutable CPU meshes. Workers build only data and
/// never call the render backend. The job system must outlive the cache.
class TerrainTileCache
{
public:
    using Mesh = std::shared_ptr<const TerrainMesh>;
    enum class Status { Pending, Ready, Failed };
    struct Result
    {
        Status status;
        Mesh mesh;
    };

    explicit TerrainTileCache(Core::JobSystem& jobs, std::size_t capacity = 24,
                              std::size_t maxInFlight = 3, std::uint64_t firstMeshId = 1);
    TerrainTileCache(const TerrainTileCache&) = delete;
    TerrainTileCache& operator=(const TerrainTileCache&) = delete;

    /// Clear previous results. Old workers finish into private storage and
    /// still count against the job limit until they finish.
    void Reset(Math::FractalNoise field, Math::TerrainGrid layout);
    /// Coordinates are global sample indices. Poll on subsequent frames
    /// while pending. Use wait only during initial scene loading on the
    /// owner thread. Never wait on a worker of the supplied job pool.
    [[nodiscard]] Result Request(std::int64_t firstX, std::int64_t firstZ, bool wait = false);
    [[nodiscard]] std::size_t Size() const noexcept { return entries_.size(); }
    [[nodiscard]] std::size_t InFlight() const noexcept;
    [[nodiscard]] std::uint64_t Scheduled() const noexcept { return scheduled_; }

private:
    struct Output { Mesh mesh; };
    struct Entry
    {
        std::int64_t x, z;
        Core::JobHandle job;
        std::shared_ptr<Output> output;
    };
    Core::JobSystem& jobs_;
    const std::size_t capacity_, maxInFlight_;
    const std::uint64_t firstMeshId_;
    Math::FractalNoise field_{};
    Math::TerrainGrid layout_{};
    std::list<Entry> entries_; // Most recently requested first.
    std::vector<Core::JobHandle> running_;
    std::uint64_t scheduled_{};
};
} // namespace SagaEngine::Render
