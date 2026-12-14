// SPDX-License-Identifier: MPL-2.0
#include "SagaEngine/Physics/TerrainColliderStream.h"
#include "SagaEngine/Math/HeightField.h"

namespace SagaEngine::Physics
{
std::optional<TerrainColliderUpdate> TerrainColliderStream::Sync(
    std::span<const TerrainColliderTile> desired, const Math::WorldOrigin& origin)
{
    if (!origin.position.IsFinite()) return {};
    std::map<Key,Entry> next;
    std::map<Key,const Math::HeightField*> pending;
    for (const auto& tile : desired)
    {
        const auto* field = tile.surface;
        if (!field || field->Width() < 2 || field->Depth() < 2) return {};
        const auto anchor = field->Anchor();
        const Key key{anchor.x,anchor.z};
        const auto [it, inserted] = next.emplace(key,Entry{BodyId::kInvalid,tile.revision,field->End()});
        if (!inserted) return {};
        const auto old = active_.find(key);
        if (old != active_.end() && origin.position == origin_.position &&
            old->second.revision == tile.revision && old->second.end == field->End() &&
            world_.GetBody(old->second.id))
            it->second.id = old->second.id;
        else
            pending.emplace(key,field);
    }

    // Allocate all bookkeeping before touching the world. Cook in anchor
    // order so input enumeration cannot change the order of new handles.
    std::vector<BodyId> created;
    created.reserve(pending.size());
    const auto rollback = [&] {
        for (auto id : created) world_.RemoveBody(id);
    };
    try
    {
        for (const auto& [key,field] : pending)
        {
            const auto id = world_.AddTerrain(*field,origin,filter_);
            if (id == BodyId::kInvalid)
            {
                rollback();
                return {};
            }
            created.push_back(id);
            next.at(key).id = id;
        }
    }
    catch (...)
    {
        rollback();
        throw;
    }

    TerrainColliderUpdate result{created.size(),next.size()-created.size(),0};
    for (const auto& [key,old] : active_)
    {
        const auto it = next.find(key);
        if (it != next.end() && it->second.id == old.id) continue;
        if (world_.RemoveBody(old.id)) ++result.removed;
    }
    active_.swap(next);
    origin_ = origin;
    return result;
}

void TerrainColliderStream::Clear()
{
    for (const auto& entry : active_) world_.RemoveBody(entry.second.id);
    active_.clear();
    origin_ = {};
}
} // namespace SagaEngine::Physics
