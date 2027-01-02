// SPDX-License-Identifier: MPL-2.0
/// @file CSharpScriptHostEntityCallbacks.cpp
/// @brief The calls C# scripts make about entities: creating, moving, finding,
///        touching, cloning, showing and destroying them.

#include "CSharpScriptHostImpl.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <unordered_set>
#include <nlohmann/json.hpp>
namespace SagaEngine::Scripting
{

[[nodiscard]] NativeCallbackStatus CSharpScriptHost::Impl::CreateEntityFromManaged(
    const std::int64_t contextHandle, const char* name, std::int64_t* entityHandle)
{
    if (entityHandle == nullptr)
    {
        return NativeCallbackStatus::InvalidArgument;
    }
    *entityHandle = 0;

    auto* state = FindInstanceByContext(contextHandle);
    if (state == nullptr)
    {
        return NativeCallbackStatus::InvalidArgument;
    }

    if (!RequireCapability(*state, kCapabilityCreateEntity, "World.CreateEntity"))
    {
        return NativeCallbackStatus::CapabilityDenied;
    }
    if (!RequireWorld(*state, "World.CreateEntity"))
    {
        return NativeCallbackStatus::WorldUnavailable;
    }

    auto result = options.world->CreateEntity(name == nullptr ? std::string{} : std::string(name));
    if (!result.Succeeded())
    {
        RecordWorldDiagnostics(*state, std::move(result.diagnostics));
        return NativeCallbackStatus::OperationFailed;
    }

    *entityHandle = static_cast<std::int64_t>(result.entity.value);
    return NativeCallbackStatus::Ok;
}

[[nodiscard]] NativeCallbackStatus CSharpScriptHost::Impl::SetPositionFromManaged(
    const std::int64_t contextHandle,
    const std::int64_t entityHandle,
    const float x,
    const float y,
    const float z)
{
    auto* state = FindInstanceByContext(contextHandle);
    if (state == nullptr)
    {
        return NativeCallbackStatus::InvalidArgument;
    }

    if (!AdmitOperation(*state, kSetPositionOperation, "Entity.SetPosition"))
    {
        return NativeCallbackStatus::CapabilityDenied;
    }
    if (!RequireWorld(*state, "Entity.SetPosition"))
    {
        return NativeCallbackStatus::WorldUnavailable;
    }
    if (entityHandle <= 0)
    {
        RecordInvalidEntityHandle(*state, entityHandle, "Entity.SetPosition");
        return NativeCallbackStatus::InvalidEntity;
    }

    auto result = options.world->SetPosition(
        ScriptEntityHandle{static_cast<std::uint64_t>(entityHandle)}, ScriptVector3{x, y, z});
    if (!result.Succeeded())
    {
        RecordWorldDiagnostics(*state, std::move(result.diagnostics));
        return NativeCallbackStatus::InvalidEntity;
    }

    return NativeCallbackStatus::Ok;
}

[[nodiscard]] NativeCallbackStatus CSharpScriptHost::Impl::GetPositionFromManaged(
    const std::int64_t contextHandle, const std::int64_t entityHandle, float* x, float* y, float* z,
    const bool worldSpace)
{
    if (x == nullptr || y == nullptr || z == nullptr)
    {
        return NativeCallbackStatus::InvalidArgument;
    }

    auto* state = FindInstanceByContext(contextHandle);
    if (state == nullptr)
    {
        return NativeCallbackStatus::InvalidArgument;
    }

    if (!AdmitOperation(*state, kGetPositionOperation, "Entity.GetPosition"))
    {
        return NativeCallbackStatus::CapabilityDenied;
    }
    if (!RequireWorld(*state, "Entity.GetPosition"))
    {
        return NativeCallbackStatus::WorldUnavailable;
    }
    if (entityHandle <= 0)
    {
        RecordInvalidEntityHandle(*state, entityHandle, "Entity.GetPosition");
        return NativeCallbackStatus::InvalidEntity;
    }

    const ScriptEntityHandle entity{static_cast<std::uint64_t>(entityHandle)};
    auto result = worldSpace ? options.world->GetWorldPosition(entity) : options.world->GetPosition(entity);
    if (!result.Succeeded())
    {
        RecordWorldDiagnostics(*state, std::move(result.diagnostics));
        return NativeCallbackStatus::InvalidEntity;
    }

    *x = result.position.x;
    *y = result.position.y;
    *z = result.position.z;
    return NativeCallbackStatus::Ok;
}

[[nodiscard]] NativeCallbackStatus CSharpScriptHost::Impl::RaycastFromManaged(
    const std::int64_t contextHandle, const float* ray, const float maxDistance,
    const std::int64_t ignoreEntity, std::int64_t* hitEntity, float* hitValues)
{
    if (ray == nullptr || hitEntity == nullptr || hitValues == nullptr || ignoreEntity < 0 ||
        !std::isfinite(maxDistance) || !(maxDistance > 0.0F))
        return NativeCallbackStatus::InvalidArgument;
    for (int index = 0; index < 6; ++index)
        if (!std::isfinite(ray[index])) return NativeCallbackStatus::InvalidArgument;
    *hitEntity = 0;
    std::fill(hitValues, hitValues + 7, 0.0F);
    auto* state = FindInstanceByContext(contextHandle);
    if (state == nullptr) return NativeCallbackStatus::InvalidArgument;
    if (!RequireCapability(*state, kCapabilityPhysics, "Physics.Raycast"))
        return NativeCallbackStatus::CapabilityDenied;
    if (!RequireWorld(*state, "Physics.Raycast")) return NativeCallbackStatus::WorldUnavailable;

    auto result = options.world->Raycast({ray[0], ray[1], ray[2]}, {ray[3], ray[4], ray[5]},
        maxDistance, ScriptEntityHandle{static_cast<std::uint64_t>(ignoreEntity)});
    if (!result.Succeeded())
    {
        RecordWorldDiagnostics(*state, std::move(result.diagnostics));
        return NativeCallbackStatus::OperationFailed;
    }
    if (!result.hit) return NativeCallbackStatus::Ok;
    *hitEntity = static_cast<std::int64_t>(result.entity.value);
    const float values[7] = {result.point.x, result.point.y, result.point.z,
        result.normal.x, result.normal.y, result.normal.z, result.distance};
    std::copy(values, values + 7, hitValues);
    return NativeCallbackStatus::Ok;
}

NativeCallbackStatus CSharpScriptHost::Impl::MatchesEntityFromManaged(
    std::int64_t contextHandle, std::int64_t handle, int mask)
{
    auto* state = FindInstanceByContext(contextHandle);
    if (!state || handle <= 0 || (mask & ~ScriptAllComponents)) return NativeCallbackStatus::InvalidArgument;
    if (mask && !RequireCapability(*state, kCapabilityEntityLookup, "Entity.Has"))
        return NativeCallbackStatus::CapabilityDenied;
    if (!options.world) return NativeCallbackStatus::WorldUnavailable;
    const ScriptEntityHandle entity{static_cast<std::uint64_t>(handle)};
    const bool matches = mask ? options.world->HasComponents(entity, mask) : options.world->Exists(entity);
    return matches ? NativeCallbackStatus::Ok : NativeCallbackStatus::InvalidEntity;
}

NativeCallbackStatus CSharpScriptHost::Impl::GetParentFromManaged(
    std::int64_t contextHandle, std::int64_t handle, std::int64_t* parent)
{
    if (!parent || handle <= 0) return NativeCallbackStatus::InvalidArgument;
    *parent = 0;
    auto* state = FindInstanceByContext(contextHandle);
    if (!state) return NativeCallbackStatus::InvalidArgument;
    if (!RequireCapability(*state, kCapabilityEntityLookup, "Entity.Parent"))
        return NativeCallbackStatus::CapabilityDenied;
    if (!RequireWorld(*state, "Entity.Parent")) return NativeCallbackStatus::WorldUnavailable;
    const ScriptEntityHandle entity{static_cast<std::uint64_t>(handle)};
    if (!options.world->Exists(entity)) return NativeCallbackStatus::InvalidEntity;
    *parent = static_cast<std::int64_t>(options.world->Parent(entity).value);
    return NativeCallbackStatus::Ok;
}

NativeCallbackStatus CSharpScriptHost::Impl::QueryEntitiesFromManaged(
    std::int64_t contextHandle, const char* classId, int mask, std::int64_t root, int flags,
    std::int64_t* entities, int capacity, int* total)
{
    // Matches HierarchyQueryFlags in LowLevel.cs.
    constexpr int includeSelf = 1;
    constexpr int parents = 2;
    if (root < 0 || (flags & ~(includeSelf | parents)) || (!root && flags) ||
        (!classId && !mask) || (mask & ~ScriptAllComponents) || !total || capacity < 0 ||
        (!entities && capacity > 0))
        return NativeCallbackStatus::InvalidArgument;
    *total = 0;
    auto* state = FindInstanceByContext(contextHandle);
    if (!state) return NativeCallbackStatus::InvalidArgument;
    const auto* operation = !root ? "World.Query" :
        (flags & parents) ? "GameObject.QueryInParents" : "GameObject.QueryInChildren";
    if (!RequireCapability(*state, kCapabilityEntityLookup, operation))
        return NativeCallbackStatus::CapabilityDenied;
    if (!RequireWorld(*state, operation)) return NativeCallbackStatus::WorldUnavailable;

    const auto emit = [&](ScriptEntityHandle entity) {
        if (*total < capacity) entities[*total] = static_cast<std::int64_t>(entity.value);
        ++*total;
    };
    const auto byClass = classId ? instancesByClass.find(classId) : instancesByClass.end();
    if (classId && byClass == instancesByClass.end()) return NativeCallbackStatus::Ok;

    std::unordered_set<std::uint64_t> scoped;
    if (root)
    {
        const ScriptEntityHandle origin{static_cast<std::uint64_t>(root)};
        if (flags & parents)
        {
            for (const auto entity : options.world->QueryInParents(origin, mask, (flags & includeSelf) != 0))
                if (!classId || byClass->second.countByEntity.contains(entity.value)) emit(entity);
            return NativeCallbackStatus::Ok;
        }
        const auto rows = options.world->QueryInChildren(origin, mask, (flags & includeSelf) != 0);
        if (!classId)
        {
            for (const auto entity : rows) emit(entity);
            return NativeCallbackStatus::Ok;
        }
        if (rows.empty()) return NativeCallbackStatus::Ok;
        scoped.reserve(rows.size());
        for (const auto entity : rows) scoped.insert(entity.value);
    }
    else if (!classId)
    {
        for (const auto entity : options.world->QueryComponents(mask)) emit(entity);
        return NativeCallbackStatus::Ok;
    }

    for (const auto& member : byClass->second.ordered)
    {
        const auto entity = member.entity;
        if (root && !scoped.contains(entity.value)) continue;
        if (!entity.value || !options.world->Exists(entity)) continue;
        if (root || !mask || options.world->HasComponents(entity, mask)) emit(entity);
    }
    return NativeCallbackStatus::Ok;
}

[[nodiscard]] NativeCallbackStatus CSharpScriptHost::Impl::GetTouchingFromManaged(
    const std::int64_t contextHandle, const std::int64_t entityHandle, std::int64_t* entities,
    const int capacity, int* total)
{
    if (entityHandle <= 0 || total == nullptr || capacity < 0 ||
        (entities == nullptr && capacity > 0))
        return NativeCallbackStatus::InvalidArgument;
    *total = 0;
    auto* state = FindInstanceByContext(contextHandle);
    if (state == nullptr) return NativeCallbackStatus::InvalidArgument;
    if (!RequireCapability(*state, kCapabilityPhysics, "Physics.Touching"))
        return NativeCallbackStatus::CapabilityDenied;
    if (!RequireWorld(*state, "Physics.Touching")) return NativeCallbackStatus::WorldUnavailable;

    // A removed object touches nothing; asking about it is not an error.
    const ScriptEntityHandle entity{static_cast<std::uint64_t>(entityHandle)};
    if (!options.world->Exists(entity)) return NativeCallbackStatus::Ok;
    auto result = options.world->Touching(entity);
    if (!result.Succeeded())
    {
        RecordWorldDiagnostics(*state, std::move(result.diagnostics));
        return NativeCallbackStatus::InvalidEntity;
    }
    int found = 0;
    for (const auto other : result.entities)
    {
        if (found < capacity) entities[found] = static_cast<std::int64_t>(other.value);
        ++found;
    }
    *total = found;
    return NativeCallbackStatus::Ok;
}

[[nodiscard]] NativeCallbackStatus CSharpScriptHost::Impl::RequestUseFromManaged(
    const std::int64_t contextHandle, const std::int64_t entityHandle)
{
    auto* state = FindInstanceByContext(contextHandle);
    if (!state || entityHandle <= 0) return NativeCallbackStatus::InvalidArgument;
    if (!RequireCapability(*state, kCapabilityInteraction, "GameObject.RequestUse"))
        return NativeCallbackStatus::CapabilityDenied;
    if (!RequireWorld(*state, "GameObject.RequestUse")) return NativeCallbackStatus::WorldUnavailable;
    const ScriptEntityHandle entity{static_cast<std::uint64_t>(entityHandle)};
    if (!options.world->Exists(entity)) return NativeCallbackStatus::InvalidEntity;
    return options.world->RequestUse(entity) ? NativeCallbackStatus::Ok : NativeCallbackStatus::OperationFailed;
}

[[nodiscard]] NativeCallbackStatus CSharpScriptHost::Impl::MoveCharacterFromManaged(
    const std::int64_t contextHandle, const std::int64_t entityHandle, const float x,
    const float y, const float z, float* values, int* flags)
{
    if (entityHandle <= 0 || values == nullptr || flags == nullptr || !std::isfinite(x) ||
        !std::isfinite(y) || !std::isfinite(z))
        return NativeCallbackStatus::InvalidArgument;
    std::fill(values, values + 6, 0.0F);
    *flags = 0;
    auto* state = FindInstanceByContext(contextHandle);
    if (state == nullptr) return NativeCallbackStatus::InvalidArgument;
    if (!RequireCapability(*state, kCapabilityPhysics, "Physics.MoveCharacter"))
        return NativeCallbackStatus::CapabilityDenied;
    if (!RequireWorld(*state, "Physics.MoveCharacter")) return NativeCallbackStatus::WorldUnavailable;

    // A removed object goes nowhere; moving it is not an error.
    const ScriptEntityHandle entity{static_cast<std::uint64_t>(entityHandle)};
    if (!options.world->Exists(entity)) return NativeCallbackStatus::InvalidEntity;
    auto result = options.world->MoveCharacter(entity, {x, y, z});
    if (!result.Succeeded())
    {
        RecordWorldDiagnostics(*state, std::move(result.diagnostics));
        return NativeCallbackStatus::OperationFailed;
    }
    const float written[6] = {result.position.x, result.position.y, result.position.z,
        result.groundNormal.x, result.groundNormal.y, result.groundNormal.z};
    std::copy(written, written + 6, values);
    *flags = (result.grounded ? 1 : 0) | (result.hitWall ? 2 : 0) |
             (result.hitCeiling ? 4 : 0) | (result.crushed ? 8 : 0);
    return NativeCallbackStatus::Ok;
}

NativeCallbackStatus CSharpScriptHost::Impl::CloneBatchFromManaged(
    const std::int64_t context, const std::int64_t source, const int count, const int visual,
    std::int64_t* first, int* width)
{
    if (source <= 0 || count <= 0 || count > 16 || (visual != 0 && visual != 1) ||
        first == nullptr || width == nullptr) return NativeCallbackStatus::InvalidArgument;
    *first = 0;
    *width = 0;
    auto* state = FindInstanceByContext(context);
    if (state == nullptr) return NativeCallbackStatus::InvalidArgument;
    if (!RequireCapability(*state, kCapabilityCreateEntity, "Clone.Create"))
        return NativeCallbackStatus::CapabilityDenied;
    if (!RequireWorld(*state, "Clone.Create")) return NativeCallbackStatus::WorldUnavailable;
    if (options.netPort && options.netPort->NetRole() != ScriptNetRole::Offline)
        return NativeCallbackStatus::OperationFailed;
    const ScriptEntityHandle entity{static_cast<std::uint64_t>(source)};
    if (!options.world->Exists(entity)) return NativeCallbackStatus::InvalidEntity;
    auto result = options.world->CloneBatch(entity, count, visual != 0, *width);
    if (!result.Succeeded()) return NativeCallbackStatus::OperationFailed;
    *first = static_cast<std::int64_t>(result.entity.value);
    return NativeCallbackStatus::Ok;
}

[[nodiscard]] NativeCallbackStatus CSharpScriptHost::Impl::CloneEntityFromManaged(
    const std::int64_t contextHandle, const std::int64_t sourceHandle, std::int64_t* copyHandle)
{
    if (sourceHandle <= 0 || copyHandle == nullptr) return NativeCallbackStatus::InvalidArgument;
    *copyHandle = 0;
    auto* state = FindInstanceByContext(contextHandle);
    if (state == nullptr) return NativeCallbackStatus::InvalidArgument;
    if (!RequireCapability(*state, kCapabilityCreateEntity, "World.Clone"))
        return NativeCallbackStatus::CapabilityDenied;
    if (!RequireWorld(*state, "World.Clone")) return NativeCallbackStatus::WorldUnavailable;

    // A removed object cannot be copied; the script gets no object back.
    const ScriptEntityHandle source{static_cast<std::uint64_t>(sourceHandle)};
    if (!options.world->Exists(source)) return NativeCallbackStatus::InvalidEntity;
    auto result = options.world->CloneEntity(source);
    if (!result.Succeeded())
    {
        RecordWorldDiagnostics(*state, std::move(result.diagnostics));
        return NativeCallbackStatus::OperationFailed;
    }
    *copyHandle = static_cast<std::int64_t>(result.entity.value);
    return NativeCallbackStatus::Ok;
}

[[nodiscard]] NativeCallbackStatus CSharpScriptHost::Impl::EntityExistsFromManaged(
    const std::int64_t contextHandle, const std::int64_t entityHandle, int* exists)
{
    if (exists == nullptr) return NativeCallbackStatus::InvalidArgument;
    *exists = 0;
    auto* state = FindInstanceByContext(contextHandle);
    if (state == nullptr) return NativeCallbackStatus::InvalidArgument;
    if (!RequireWorld(*state, "Entity.Exists")) return NativeCallbackStatus::WorldUnavailable;
    *exists = entityHandle > 0 &&
        options.world->Exists(ScriptEntityHandle{static_cast<std::uint64_t>(entityHandle)}) ? 1 : 0;
    return NativeCallbackStatus::Ok;
}

namespace
{
/// Shared argument check for the batch position calls.
[[nodiscard]] bool ValidBatch(const std::int64_t* entities, const int count,
                              const void* positions) noexcept
{
    return count >= 0 && count <= std::numeric_limits<int>::max() / 3 &&
           (count == 0 || (entities != nullptr && positions != nullptr));
}

} // namespace

[[nodiscard]] NativeCallbackStatus CSharpScriptHost::Impl::GetEntityPositionsFromManaged(
    const std::int64_t contextHandle, const std::int64_t* entities, const int count,
    float* positions)
{
    if (!ValidBatch(entities, count, positions)) return NativeCallbackStatus::InvalidArgument;
    auto* state = FindInstanceByContext(contextHandle);
    if (state == nullptr) return NativeCallbackStatus::InvalidArgument;
    if (!AdmitOperation(*state, kGetPositionOperation, "Entity.GetPosition"))
        return NativeCallbackStatus::CapabilityDenied;
    if (!RequireWorld(*state, "Entity.GetPosition")) return NativeCallbackStatus::WorldUnavailable;

    for (int index = 0; index < count; ++index)
    {
        if (entities[index] <= 0)
        {
            RecordInvalidEntityHandle(*state, entities[index], "Entity.GetPosition");
            return NativeCallbackStatus::InvalidEntity;
        }
        auto result = options.world->GetPosition(
            ScriptEntityHandle{static_cast<std::uint64_t>(entities[index])});
        if (!result.Succeeded())
        {
            RecordWorldDiagnostics(*state, std::move(result.diagnostics));
            return NativeCallbackStatus::InvalidEntity;
        }
        positions[index * 3] = result.position.x;
        positions[index * 3 + 1] = result.position.y;
        positions[index * 3 + 2] = result.position.z;
    }
    return NativeCallbackStatus::Ok;
}

[[nodiscard]] NativeCallbackStatus CSharpScriptHost::Impl::SetEntityPositionsFromManaged(
    const std::int64_t contextHandle, const std::int64_t* entities, const int count,
    const float* positions)
{
    if (!ValidBatch(entities, count, positions)) return NativeCallbackStatus::InvalidArgument;
    for (int index = 0; index < count * 3; ++index)
        if (!std::isfinite(positions[index])) return NativeCallbackStatus::InvalidArgument;
    auto* state = FindInstanceByContext(contextHandle);
    if (state == nullptr) return NativeCallbackStatus::InvalidArgument;
    if (!AdmitOperation(*state, kSetPositionOperation, "Entity.SetPosition"))
        return NativeCallbackStatus::CapabilityDenied;
    if (!RequireWorld(*state, "Entity.SetPosition")) return NativeCallbackStatus::WorldUnavailable;

    // an old query can still hold a destroyed object so check the whole batch first
    for (int index = 0; index < count; ++index)
    {
        if (entities[index] <= 0 ||
            !options.world->Exists(ScriptEntityHandle{static_cast<std::uint64_t>(entities[index])}))
        {
            RecordInvalidEntityHandle(*state, entities[index], "Entity.SetPosition");
            return NativeCallbackStatus::InvalidEntity;
        }
    }
    for (int index = 0; index < count; ++index)
    {
        auto result = options.world->SetPosition(
            ScriptEntityHandle{static_cast<std::uint64_t>(entities[index])},
            ScriptVector3{positions[index * 3], positions[index * 3 + 1], positions[index * 3 + 2]});
        if (!result.Succeeded())
        {
            RecordWorldDiagnostics(*state, std::move(result.diagnostics));
            return NativeCallbackStatus::InvalidEntity;
        }
    }
    return NativeCallbackStatus::Ok;
}

[[nodiscard]] NativeCallbackStatus CSharpScriptHost::Impl::FindEntityFromManaged(
    const std::int64_t contextHandle, const char* stableId, std::int64_t* entityHandle)
{
    if (stableId == nullptr || entityHandle == nullptr)
        return NativeCallbackStatus::InvalidArgument;
    *entityHandle = 0;
    auto* state = FindInstanceByContext(contextHandle);
    if (state == nullptr) return NativeCallbackStatus::InvalidArgument;
    if (!RequireCapability(*state, kCapabilityEntityLookup, "World.FindEntity"))
        return NativeCallbackStatus::CapabilityDenied;
    if (!RequireWorld(*state, "World.FindEntity"))
        return NativeCallbackStatus::WorldUnavailable;
    const auto result = options.world->FindEntity(stableId);
    if (!result.Succeeded()) return NativeCallbackStatus::InvalidEntity;
    *entityHandle = static_cast<std::int64_t>(result.entity.value);
    return NativeCallbackStatus::Ok;
}

[[nodiscard]] NativeCallbackStatus CSharpScriptHost::Impl::SetEntityActiveFromManaged(
    const std::int64_t contextHandle, const std::int64_t entityHandle, const int active)
{
    auto* state = FindInstanceByContext(contextHandle);
    if (state == nullptr || entityHandle <= 0) return NativeCallbackStatus::InvalidArgument;
    if (!RequireCapability(*state, kCapabilityEntityActive, "Entity.SetActive"))
        return NativeCallbackStatus::CapabilityDenied;
    if (!RequireWorld(*state, "Entity.SetActive"))
        return NativeCallbackStatus::WorldUnavailable;
    return options.world->SetActive(
               {static_cast<std::uint64_t>(entityHandle)}, active != 0).Succeeded()
        ? NativeCallbackStatus::Ok : NativeCallbackStatus::InvalidEntity;
}

[[nodiscard]] NativeCallbackStatus CSharpScriptHost::Impl::GetEntityActiveFromManaged(
    const std::int64_t contextHandle, const std::int64_t entityHandle, int* active)
{
    if (active == nullptr) return NativeCallbackStatus::InvalidArgument;
    auto* state = FindInstanceByContext(contextHandle);
    if (state == nullptr || entityHandle <= 0) return NativeCallbackStatus::InvalidArgument;
    if (!RequireCapability(*state, kCapabilityEntityActive, "Entity.GetActive"))
        return NativeCallbackStatus::CapabilityDenied;
    if (!RequireWorld(*state, "Entity.GetActive"))
        return NativeCallbackStatus::WorldUnavailable;
    const auto result =
        options.world->GetActive({static_cast<std::uint64_t>(entityHandle)});
    if (!result.Succeeded()) return NativeCallbackStatus::InvalidEntity;
    *active = result.value ? 1 : 0;
    return NativeCallbackStatus::Ok;
}

namespace
{
[[nodiscard]] bool AllFinite(const float x, const float y, const float z, const float w) noexcept
{
    return std::isfinite(x) && std::isfinite(y) && std::isfinite(z) && std::isfinite(w);
}

[[nodiscard]] std::string_view VectorOperationName(const int property, const bool write) noexcept
{
    switch (static_cast<EntityVectorProperty>(property))
    {
    case EntityVectorProperty::Rotation: return write ? "Entity.SetRotation" : "Entity.GetRotation";
    case EntityVectorProperty::Scale: return write ? "Entity.SetScale" : "Entity.GetScale";
    case EntityVectorProperty::Color: return write ? "Entity.SetColor" : "Entity.GetColor";
    case EntityVectorProperty::Velocity: return write ? "Physics.SetVelocity" : "Physics.GetVelocity";
    case EntityVectorProperty::AngularVelocity:
        return write ? "Physics.SetAngularVelocity" : "Physics.GetAngularVelocity";
    // Pushes are commands; there is nothing to read back.
    case EntityVectorProperty::Force: return write ? "Physics.AddForce" : "";
    case EntityVectorProperty::Impulse: return write ? "Physics.AddImpulse" : "";
    case EntityVectorProperty::Torque: return write ? "Physics.AddTorque" : "";
    case EntityVectorProperty::LightColor: return write ? "Light.SetColor" : "Light.GetColor";
    case EntityVectorProperty::LightShape: return write ? "Light.SetShape" : "Light.GetShape";
    }
    return {};
}

[[nodiscard]] std::string_view VectorCapability(const int property, const bool write) noexcept
{
    switch (static_cast<EntityVectorProperty>(property))
    {
    case EntityVectorProperty::Color:
    case EntityVectorProperty::LightColor:
    case EntityVectorProperty::LightShape: return kCapabilityAppearance;
    case EntityVectorProperty::Velocity:
    case EntityVectorProperty::AngularVelocity:
    case EntityVectorProperty::Force:
    case EntityVectorProperty::Impulse:
    case EntityVectorProperty::Torque: return kCapabilityPhysics;
    default: return write ? kCapabilityTransformWrite : kCapabilityTransformRead;
    }
}

} // namespace

[[nodiscard]] NativeCallbackStatus CSharpScriptHost::Impl::SetEntityVectorFromManaged(
    const std::int64_t contextHandle, const std::int64_t entityHandle, const int property,
    const float x, const float y, const float z, const float w)
{
    const auto operation = VectorOperationName(property, true);
    if (operation.empty() || !AllFinite(x, y, z, w)) return NativeCallbackStatus::InvalidArgument;
    InstanceState* state = nullptr;
    const auto admitted = AdmitEntityOperation(
        contextHandle, entityHandle, VectorCapability(property, true), operation, state);
    if (admitted != NativeCallbackStatus::Ok) return admitted;

    const ScriptEntityHandle entity{static_cast<std::uint64_t>(entityHandle)};
    ScriptHostOperationResult result;
    switch (static_cast<EntityVectorProperty>(property))
    {
    case EntityVectorProperty::Rotation:
    {
        const float length = std::sqrt(x * x + y * y + z * z + w * w);
        if (length < 1.0e-6F) return NativeCallbackStatus::InvalidArgument;
        result = options.world->SetRotation(entity, {x / length, y / length, z / length, w / length});
        break;
    }
    case EntityVectorProperty::Scale:
        result = options.world->SetScale(entity, {x, y, z});
        break;
    case EntityVectorProperty::Color:
        result = options.world->SetColor(entity, {x, y, z, w});
        break;
    case EntityVectorProperty::Velocity:
        result = options.world->SetPhysicsVector(entity, ScriptPhysicsVector::Velocity, {x, y, z});
        break;
    case EntityVectorProperty::AngularVelocity:
        result = options.world->SetPhysicsVector(
            entity, ScriptPhysicsVector::AngularVelocity, {x, y, z});
        break;
    case EntityVectorProperty::Force:
        result = options.world->ApplyForce(entity, ScriptForceMode::Force, {x, y, z});
        break;
    case EntityVectorProperty::Impulse:
        result = options.world->ApplyForce(entity, ScriptForceMode::Impulse, {x, y, z});
        break;
    case EntityVectorProperty::Torque:
        result = options.world->ApplyForce(entity, ScriptForceMode::Torque, {x, y, z});
        break;
    case EntityVectorProperty::LightColor:
    case EntityVectorProperty::LightShape:
    {
        // Each call changes half of the light; read the rest back first.
        auto current = options.world->GetLight(entity);
        if (!current.Succeeded())
        {
            result.diagnostics = std::move(current.diagnostics);
            break;
        }
        auto light = current.light;
        if (static_cast<EntityVectorProperty>(property) == EntityVectorProperty::LightColor)
        {
            light.color = {x, y, z, 1.0F};
            light.intensity = w;
        }
        else
        {
            light.range = x;
            light.innerConeDegrees = y;
            light.outerConeDegrees = z;
        }
        result = options.world->SetLight(entity, light);
        break;
    }
    }
    if (!result.Succeeded())
    {
        RecordWorldDiagnostics(*state, std::move(result.diagnostics));
        return NativeCallbackStatus::InvalidEntity;
    }
    return NativeCallbackStatus::Ok;
}

[[nodiscard]] NativeCallbackStatus CSharpScriptHost::Impl::GetEntityVectorFromManaged(
    const std::int64_t contextHandle, const std::int64_t entityHandle, const int property,
    float* values)
{
    const auto operation = VectorOperationName(property, false);
    if (operation.empty() || values == nullptr) return NativeCallbackStatus::InvalidArgument;
    InstanceState* state = nullptr;
    const auto admitted = AdmitEntityOperation(
        contextHandle, entityHandle, VectorCapability(property, false), operation, state);
    if (admitted != NativeCallbackStatus::Ok) return admitted;

    const ScriptEntityHandle entity{static_cast<std::uint64_t>(entityHandle)};
    std::vector<ScriptDiagnostic> diagnostics;
    bool succeeded = false;
    switch (static_cast<EntityVectorProperty>(property))
    {
    case EntityVectorProperty::Rotation:
    {
        auto result = options.world->GetRotation(entity);
        succeeded = result.Succeeded();
        diagnostics = std::move(result.diagnostics);
        values[0] = result.rotation.x;
        values[1] = result.rotation.y;
        values[2] = result.rotation.z;
        values[3] = result.rotation.w;
        break;
    }
    case EntityVectorProperty::Scale:
    {
        auto result = options.world->GetScale(entity);
        succeeded = result.Succeeded();
        diagnostics = std::move(result.diagnostics);
        values[0] = result.value.x;
        values[1] = result.value.y;
        values[2] = result.value.z;
        values[3] = 0.0F;
        break;
    }
    case EntityVectorProperty::Color:
    {
        auto result = options.world->GetColor(entity);
        succeeded = result.Succeeded();
        diagnostics = std::move(result.diagnostics);
        values[0] = result.color.r;
        values[1] = result.color.g;
        values[2] = result.color.b;
        values[3] = result.color.a;
        break;
    }
    case EntityVectorProperty::Velocity:
    case EntityVectorProperty::AngularVelocity:
    {
        auto result = options.world->GetPhysicsVector(entity,
            static_cast<EntityVectorProperty>(property) == EntityVectorProperty::Velocity
                ? ScriptPhysicsVector::Velocity : ScriptPhysicsVector::AngularVelocity);
        succeeded = result.Succeeded();
        diagnostics = std::move(result.diagnostics);
        values[0] = result.value.x;
        values[1] = result.value.y;
        values[2] = result.value.z;
        values[3] = 0.0F;
        break;
    }
    case EntityVectorProperty::LightColor:
    case EntityVectorProperty::LightShape:
    {
        auto result = options.world->GetLight(entity);
        succeeded = result.Succeeded();
        diagnostics = std::move(result.diagnostics);
        const auto& light = result.light;
        const bool color = static_cast<EntityVectorProperty>(property) == EntityVectorProperty::LightColor;
        values[0] = color ? light.color.r : light.range;
        values[1] = color ? light.color.g : light.innerConeDegrees;
        values[2] = color ? light.color.b : light.outerConeDegrees;
        values[3] = color ? light.intensity : 0.0F;
        break;
    }
    case EntityVectorProperty::Force:
    case EntityVectorProperty::Impulse:
    case EntityVectorProperty::Torque: return NativeCallbackStatus::InvalidArgument;
    }
    if (!succeeded)
    {
        RecordWorldDiagnostics(*state, std::move(diagnostics));
        return NativeCallbackStatus::InvalidEntity;
    }
    return NativeCallbackStatus::Ok;
}

[[nodiscard]] NativeCallbackStatus CSharpScriptHost::Impl::SetEntityVisibleFromManaged(
    const std::int64_t contextHandle, const std::int64_t entityHandle, const int visible)
{
    InstanceState* state = nullptr;
    const auto admitted = AdmitEntityOperation(
        contextHandle, entityHandle, kCapabilityAppearance, "Entity.SetVisible", state);
    if (admitted != NativeCallbackStatus::Ok) return admitted;
    auto result = options.world->SetVisible(
        {static_cast<std::uint64_t>(entityHandle)}, visible != 0);
    if (!result.Succeeded())
    {
        RecordWorldDiagnostics(*state, std::move(result.diagnostics));
        return NativeCallbackStatus::InvalidEntity;
    }
    return NativeCallbackStatus::Ok;
}

[[nodiscard]] NativeCallbackStatus CSharpScriptHost::Impl::GetEntityVisibleFromManaged(
    const std::int64_t contextHandle, const std::int64_t entityHandle, int* visible)
{
    if (visible == nullptr) return NativeCallbackStatus::InvalidArgument;
    InstanceState* state = nullptr;
    const auto admitted = AdmitEntityOperation(
        contextHandle, entityHandle, kCapabilityAppearance, "Entity.GetVisible", state);
    if (admitted != NativeCallbackStatus::Ok) return admitted;
    auto result = options.world->GetVisible({static_cast<std::uint64_t>(entityHandle)});
    if (!result.Succeeded())
    {
        RecordWorldDiagnostics(*state, std::move(result.diagnostics));
        return NativeCallbackStatus::InvalidEntity;
    }
    *visible = result.value ? 1 : 0;
    return NativeCallbackStatus::Ok;
}

NativeCallbackStatus CSharpScriptHost::Impl::GetHierarchyFlagFromManaged(
    std::int64_t contextHandle, std::int64_t entityHandle, bool visibility, int* value)
{
    if (!value) return NativeCallbackStatus::InvalidArgument;
    *value = 0;
    InstanceState* state = nullptr;
    const auto admitted = AdmitEntityOperation(contextHandle, entityHandle,
        visibility ? kCapabilityAppearance : kCapabilityEntityActive,
        visibility ? "Entity.GetVisibleInHierarchy" : "Entity.GetActiveInHierarchy", state);
    if (admitted != NativeCallbackStatus::Ok) return admitted;
    const ScriptEntityHandle entity{static_cast<std::uint64_t>(entityHandle)};
    auto result = visibility ? options.world->GetVisibleInHierarchy(entity)
                             : options.world->GetActiveInHierarchy(entity);
    if (!result.Succeeded())
    {
        RecordWorldDiagnostics(*state, std::move(result.diagnostics));
        return NativeCallbackStatus::InvalidEntity;
    }
    *value = result.value ? 1 : 0;
    return NativeCallbackStatus::Ok;
}

[[nodiscard]] NativeCallbackStatus CSharpScriptHost::Impl::DestroyEntityFromManaged(
    const std::int64_t contextHandle, const std::int64_t entityHandle)
{
    InstanceState* state = nullptr;
    const auto admitted = AdmitEntityOperation(
        contextHandle, entityHandle, kCapabilityDestroyEntity, "World.DestroyEntity", state);
    if (admitted != NativeCallbackStatus::Ok) return admitted;
    auto result = options.world->DestroyEntity({static_cast<std::uint64_t>(entityHandle)});
    if (!result.Succeeded())
    {
        RecordWorldDiagnostics(*state, std::move(result.diagnostics));
        return NativeCallbackStatus::InvalidEntity;
    }
    return NativeCallbackStatus::Ok;
}

} // namespace SagaEngine::Scripting
