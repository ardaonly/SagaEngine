// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "SagaEngine/Physics/RigidBodyWorld.h"
#include <map>
#include <utility>

namespace SagaEngine::Physics
{
/// Borrowed until Sync returns. Change revision whenever samples or spacing
/// change at the same anchor. Equal revisions let a tile keep its BodyId.
struct TerrainColliderTile
{
    const Math::HeightField* surface{};
    std::uint64_t revision{};
};

struct TerrainColliderUpdate
{
    std::size_t added{}, retained{}, removed{};
};

/// Maintains the desired set of static terrain bodies between physics ticks.
/// The owner supplies non-overlapping tiles and keeps the world alive for
/// the stream's lifetime. Other bodies remain under the owner's control.
class TerrainColliderStream
{
public:
    explicit TerrainColliderStream(RigidBodyWorld& world, CollisionFilter filter = {})
        : world_(world), filter_(filter) {}
    ~TerrainColliderStream() { Clear(); }
    TerrainColliderStream(const TerrainColliderStream&) = delete;
    TerrainColliderStream& operator=(const TerrainColliderStream&) = delete;

    /// Stage additions before removing old bodies. Allow capacity for both
    /// sets during replacement. On failure the previous set stays available.
    /// Changing the frame position rebuilds terrain in the new local frame.
    /// Rebase any non-terrain bodies separately after a successful change.
    [[nodiscard]] std::optional<TerrainColliderUpdate> Sync(
        std::span<const TerrainColliderTile> desired, const Math::WorldOrigin& origin = {});
    [[nodiscard]] std::size_t Size() const noexcept { return active_.size(); }
    [[nodiscard]] const Math::WorldOrigin& Origin() const noexcept { return origin_; }
    void Clear();

private:
    using Key = std::pair<double,double>;
    struct Entry
    {
        BodyId id;
        std::uint64_t revision;
        Math::Vec3d end;
    };
    RigidBodyWorld& world_;
    CollisionFilter filter_;
    Math::WorldOrigin origin_{};
    std::map<Key,Entry> active_;
};
} // namespace SagaEngine::Physics
