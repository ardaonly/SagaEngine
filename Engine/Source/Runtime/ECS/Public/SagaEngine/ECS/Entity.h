// SPDX-License-Identifier: MPL-2.0
#pragma once
#include <cstdint>
#include <type_traits>

namespace SagaEngine::ECS
{

using EntityId = uint32_t;
using EntityVersion = uint16_t;

constexpr EntityId INVALID_ENTITY_ID = UINT32_MAX;

/// Identity supplied by a snapshot before binding to a local world.
struct EntityKey
{
    EntityId id{INVALID_ENTITY_ID};
    EntityVersion version{0};
};

/// Process-local reference. WorldState::IsValid also checks liveness.
struct EntityHandle
{
    EntityId id{INVALID_ENTITY_ID};
    EntityVersion version{0};
    uint64_t world{0};

    [[nodiscard]] constexpr bool IsValid() const noexcept
    {
        return id != INVALID_ENTITY_ID && world != 0;
    }
    bool operator==(const EntityHandle&) const = default;
};

class Entity
{
public:
    Entity();
    explicit Entity(EntityHandle handle);
    
    EntityHandle GetHandle() const { return m_Handle; }
    EntityId GetId() const { return m_Handle.id; }
    EntityVersion GetVersion() const { return m_Handle.version; }
    bool IsValid() const { return m_Handle.IsValid(); }
    void Invalidate();
    
private:
    EntityHandle m_Handle;
};

} // namespace SagaEngine::ECS
