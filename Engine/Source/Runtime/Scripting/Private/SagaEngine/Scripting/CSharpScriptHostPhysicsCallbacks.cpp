// SPDX-License-Identifier: MPL-2.0
/// @file CSharpScriptHostPhysicsCallbacks.cpp
/// @brief The physics package's engine calls: one call for many bodies,
///        body settings, forces at a point and layer queries.
///
/// The batch calls cross from C# once and loop here, which is what makes the
/// low level faster than calling the high level per object. They skip an
/// entity without a body instead of failing, and say how many took the call.
/// A setting that an entity's body cannot take fails without a diagnostic,
/// so a script can ask whether an object has a body at all; a handle that
/// names no entity records the usual invalid-entity diagnostic.

#include "CSharpScriptHostImpl.hpp"

#include <algorithm>
#include <cmath>

namespace SagaEngine::Scripting
{
namespace
{
/// The most entities or rays one batch call takes.
constexpr int kMaxBatch = 1 << 20;

/// What a batch call does to each body.
enum class PhysicsBatchKind : int
{
    SetVelocity = 0,
    SetAngularVelocity = 1,
    Force = 2,
    Impulse = 3,
    Torque = 4,
};

[[nodiscard]] bool Finite(const float* values, const int count) noexcept
{
    for (int index = 0; index < count; ++index)
        if (!std::isfinite(values[index])) return false;
    return true;
}

[[nodiscard]] ScriptEntityHandle Entity(const std::int64_t handle) noexcept
{
    return ScriptEntityHandle{handle > 0 ? static_cast<std::uint64_t>(handle) : 0};
}
} // namespace

NativeCallbackStatus CSharpScriptHost::Impl::PhysicsApplyBatchFromManaged(const std::int64_t contextHandle,
    const std::int64_t* entities, const int count, const int kind, const float* values, const int uniform,
    int* applied)
{
    if (applied == nullptr || count < 0 || count > kMaxBatch || (count > 0 && entities == nullptr) ||
        values == nullptr || kind < 0 || kind > static_cast<int>(PhysicsBatchKind::Torque))
        return NativeCallbackStatus::InvalidArgument;
    *applied = 0;
    if (!Finite(values, uniform != 0 ? 3 : 3 * count)) return NativeCallbackStatus::InvalidArgument;
    auto* state = FindInstanceByContext(contextHandle);
    if (state == nullptr) return NativeCallbackStatus::InvalidArgument;
    if (!RequireCapability(*state, kCapabilityPhysics, "Physics.ApplyBatch"))
        return NativeCallbackStatus::CapabilityDenied;
    if (!RequireWorld(*state, "Physics.ApplyBatch")) return NativeCallbackStatus::WorldUnavailable;

    auto& world = *options.world;
    for (int index = 0; index < count; ++index)
    {
        const auto entity = Entity(entities[index]);
        if (!entity.IsValid()) continue;
        const float* vector = uniform != 0 ? values : values + 3 * index;
        const ScriptVector3 value{vector[0], vector[1], vector[2]};
        ScriptHostOperationResult result;
        switch (static_cast<PhysicsBatchKind>(kind))
        {
        case PhysicsBatchKind::SetVelocity:
            result = world.SetPhysicsVector(entity, ScriptPhysicsVector::Velocity, value);
            break;
        case PhysicsBatchKind::SetAngularVelocity:
            result = world.SetPhysicsVector(entity, ScriptPhysicsVector::AngularVelocity, value);
            break;
        case PhysicsBatchKind::Force:
            result = world.ApplyForce(entity, ScriptForceMode::Force, value);
            break;
        case PhysicsBatchKind::Impulse:
            result = world.ApplyForce(entity, ScriptForceMode::Impulse, value);
            break;
        case PhysicsBatchKind::Torque:
            result = world.ApplyForce(entity, ScriptForceMode::Torque, value);
            break;
        }
        if (result.Succeeded()) ++*applied;
    }
    return NativeCallbackStatus::Ok;
}

NativeCallbackStatus CSharpScriptHost::Impl::PhysicsReadBatchFromManaged(const std::int64_t contextHandle,
    const std::int64_t* entities, const int count, const int kind, float* values, int* found)
{
    if (found == nullptr || count < 0 || count > kMaxBatch || (count > 0 && (entities == nullptr || values == nullptr)) ||
        (kind != 0 && kind != 1))
        return NativeCallbackStatus::InvalidArgument;
    *found = 0;
    if (count > 0) std::fill(values, values + 3 * count, 0.0F);
    auto* state = FindInstanceByContext(contextHandle);
    if (state == nullptr) return NativeCallbackStatus::InvalidArgument;
    if (!RequireCapability(*state, kCapabilityPhysics, "Physics.ReadBatch"))
        return NativeCallbackStatus::CapabilityDenied;
    if (!RequireWorld(*state, "Physics.ReadBatch")) return NativeCallbackStatus::WorldUnavailable;

    const auto vector = kind == 0 ? ScriptPhysicsVector::Velocity : ScriptPhysicsVector::AngularVelocity;
    for (int index = 0; index < count; ++index)
    {
        const auto entity = Entity(entities[index]);
        if (!entity.IsValid()) continue;
        const auto result = options.world->GetPhysicsVector(entity, vector);
        if (!result.Succeeded()) continue;
        values[3 * index] = result.value.x;
        values[3 * index + 1] = result.value.y;
        values[3 * index + 2] = result.value.z;
        ++*found;
    }
    return NativeCallbackStatus::Ok;
}

NativeCallbackStatus CSharpScriptHost::Impl::PhysicsBodySettingFromManaged(const std::int64_t contextHandle,
    const std::int64_t entityHandle, const int setting, const int write, double* value)
{
    if (value == nullptr || setting < 0 || setting > static_cast<int>(ScriptBodySetting::Grounded) ||
        (write != 0 && !std::isfinite(*value)))
        return NativeCallbackStatus::InvalidArgument;
    InstanceState* state = nullptr;
    const auto operation = write != 0 ? "Physics.SetBodySetting" : "Physics.GetBodySetting";
    const auto admitted = AdmitEntityOperation(contextHandle, entityHandle, kCapabilityPhysics, operation, state);
    if (admitted != NativeCallbackStatus::Ok) return admitted;

    const auto entity = Entity(entityHandle);
    const auto kind = static_cast<ScriptBodySetting>(setting);
    if (write != 0)
    {
        auto result = options.world->SetBodySetting(entity, kind, *value);
        if (result.Succeeded()) return NativeCallbackStatus::Ok;
        if (result.diagnostics.empty()) return NativeCallbackStatus::OperationFailed;
        RecordWorldDiagnostics(*state, std::move(result.diagnostics));
        return NativeCallbackStatus::InvalidEntity;
    }
    *value = 0.0;
    auto result = options.world->GetBodySetting(entity, kind);
    if (result.Succeeded())
    {
        *value = result.value;
        return NativeCallbackStatus::Ok;
    }
    if (result.diagnostics.empty()) return NativeCallbackStatus::OperationFailed;
    RecordWorldDiagnostics(*state, std::move(result.diagnostics));
    return NativeCallbackStatus::InvalidEntity;
}

NativeCallbackStatus CSharpScriptHost::Impl::PhysicsForceAtPointFromManaged(const std::int64_t contextHandle,
    const std::int64_t entityHandle, const int mode, const float* forceAndPoint)
{
    if (forceAndPoint == nullptr || (mode != 0 && mode != 1) || !Finite(forceAndPoint, 6))
        return NativeCallbackStatus::InvalidArgument;
    InstanceState* state = nullptr;
    const auto admitted =
        AdmitEntityOperation(contextHandle, entityHandle, kCapabilityPhysics, "Physics.ForceAtPoint", state);
    if (admitted != NativeCallbackStatus::Ok) return admitted;
    auto result = options.world->ApplyForceAtPoint(Entity(entityHandle),
        mode == 0 ? ScriptForceMode::Force : ScriptForceMode::Impulse,
        {forceAndPoint[0], forceAndPoint[1], forceAndPoint[2]},
        {forceAndPoint[3], forceAndPoint[4], forceAndPoint[5]});
    if (result.Succeeded()) return NativeCallbackStatus::Ok;
    if (result.diagnostics.empty()) return NativeCallbackStatus::OperationFailed;
    RecordWorldDiagnostics(*state, std::move(result.diagnostics));
    return NativeCallbackStatus::InvalidEntity;
}

NativeCallbackStatus CSharpScriptHost::Impl::PhysicsOverlapSphereFromManaged(const std::int64_t contextHandle,
    const float* centreAndRadius, const std::uint32_t layers, const std::int64_t ignore,
    std::int64_t* entities, const int capacity, int* total)
{
    if (centreAndRadius == nullptr || total == nullptr || capacity < 0 ||
        (capacity > 0 && entities == nullptr) || ignore < 0 || !Finite(centreAndRadius, 4) ||
        !(centreAndRadius[3] > 0.0F))
        return NativeCallbackStatus::InvalidArgument;
    *total = 0;
    auto* state = FindInstanceByContext(contextHandle);
    if (state == nullptr) return NativeCallbackStatus::InvalidArgument;
    if (!RequireCapability(*state, kCapabilityPhysics, "Physics.OverlapSphere"))
        return NativeCallbackStatus::CapabilityDenied;
    if (!RequireWorld(*state, "Physics.OverlapSphere")) return NativeCallbackStatus::WorldUnavailable;

    const auto result = options.world->OverlapSphere(
        {centreAndRadius[0], centreAndRadius[1], centreAndRadius[2]}, centreAndRadius[3], layers, Entity(ignore));
    if (!result.Succeeded()) return NativeCallbackStatus::OperationFailed;
    const auto written = std::min<std::size_t>(result.entities.size(), static_cast<std::size_t>(capacity));
    for (std::size_t index = 0; index < written; ++index)
        entities[index] = static_cast<std::int64_t>(result.entities[index].value);
    *total = static_cast<int>(std::min<std::size_t>(result.entities.size(), static_cast<std::size_t>(kMaxBatch)));
    return NativeCallbackStatus::Ok;
}

NativeCallbackStatus CSharpScriptHost::Impl::PhysicsRaycastBatchFromManaged(const std::int64_t contextHandle,
    const float* rays, const int count, const float maxDistance, const std::uint32_t layers,
    const std::int64_t ignore, std::int64_t* hitEntities, float* hitValues, int* hits)
{
    if (hits == nullptr || count < 0 || count > kMaxBatch || ignore < 0 ||
        (count > 0 && (rays == nullptr || hitEntities == nullptr || hitValues == nullptr)) ||
        !std::isfinite(maxDistance) || !(maxDistance > 0.0F))
        return NativeCallbackStatus::InvalidArgument;
    *hits = 0;
    if (!Finite(rays, 6 * count)) return NativeCallbackStatus::InvalidArgument;
    std::fill(hitEntities, hitEntities + count, 0);
    std::fill(hitValues, hitValues + 7 * count, 0.0F);
    auto* state = FindInstanceByContext(contextHandle);
    if (state == nullptr) return NativeCallbackStatus::InvalidArgument;
    if (!RequireCapability(*state, kCapabilityPhysics, "Physics.RaycastBatch"))
        return NativeCallbackStatus::CapabilityDenied;
    if (!RequireWorld(*state, "Physics.RaycastBatch")) return NativeCallbackStatus::WorldUnavailable;

    for (int index = 0; index < count; ++index)
    {
        const float* ray = rays + 6 * index;
        const auto result = options.world->RaycastLayers({ray[0], ray[1], ray[2]}, {ray[3], ray[4], ray[5]},
            maxDistance, Entity(ignore), layers);
        // A zero direction is a miss for that ray, not a failed batch.
        if (!result.Succeeded() || !result.hit) continue;
        hitEntities[index] = static_cast<std::int64_t>(result.entity.value);
        float* out = hitValues + 7 * index;
        out[0] = result.point.x;
        out[1] = result.point.y;
        out[2] = result.point.z;
        out[3] = result.normal.x;
        out[4] = result.normal.y;
        out[5] = result.normal.z;
        out[6] = result.distance;
        ++*hits;
    }
    return NativeCallbackStatus::Ok;
}

#define SAGA_PHYSICS_CALLBACK_BODY(expression)                                        \
    try                                                                               \
    {                                                                                 \
        auto* impl = LookupContext(contextHandle);                                    \
        return impl == nullptr                                                        \
            ? static_cast<int>(NativeCallbackStatus::InvalidArgument)                 \
            : static_cast<int>(expression);                                           \
    }                                                                                 \
    catch (...)                                                                       \
    {                                                                                 \
        return static_cast<int>(NativeCallbackStatus::OperationFailed);               \
    }

int CSharpScriptHost::Impl::PhysicsApplyBatchCallback(const std::int64_t contextHandle,
    const std::int64_t* entities, const int count, const int kind, const float* values, const int uniform,
    int* applied) noexcept
{
    SAGA_PHYSICS_CALLBACK_BODY(
        impl->PhysicsApplyBatchFromManaged(contextHandle, entities, count, kind, values, uniform, applied))
}

int CSharpScriptHost::Impl::PhysicsReadBatchCallback(const std::int64_t contextHandle,
    const std::int64_t* entities, const int count, const int kind, float* values, int* found) noexcept
{
    SAGA_PHYSICS_CALLBACK_BODY(
        impl->PhysicsReadBatchFromManaged(contextHandle, entities, count, kind, values, found))
}

int CSharpScriptHost::Impl::PhysicsBodySettingCallback(const std::int64_t contextHandle,
    const std::int64_t entity, const int setting, const int write, double* value) noexcept
{
    SAGA_PHYSICS_CALLBACK_BODY(impl->PhysicsBodySettingFromManaged(contextHandle, entity, setting, write, value))
}

int CSharpScriptHost::Impl::PhysicsForceAtPointCallback(const std::int64_t contextHandle,
    const std::int64_t entity, const int mode, const float* forceAndPoint) noexcept
{
    SAGA_PHYSICS_CALLBACK_BODY(impl->PhysicsForceAtPointFromManaged(contextHandle, entity, mode, forceAndPoint))
}

int CSharpScriptHost::Impl::PhysicsOverlapSphereCallback(const std::int64_t contextHandle,
    const float* centreAndRadius, const std::uint32_t layers, const std::int64_t ignore, std::int64_t* entities,
    const int capacity, int* total) noexcept
{
    SAGA_PHYSICS_CALLBACK_BODY(impl->PhysicsOverlapSphereFromManaged(
        contextHandle, centreAndRadius, layers, ignore, entities, capacity, total))
}

int CSharpScriptHost::Impl::PhysicsRaycastBatchCallback(const std::int64_t contextHandle, const float* rays,
    const int count, const float maxDistance, const std::uint32_t layers, const std::int64_t ignore,
    std::int64_t* hitEntities, float* hitValues, int* hits) noexcept
{
    SAGA_PHYSICS_CALLBACK_BODY(impl->PhysicsRaycastBatchFromManaged(
        contextHandle, rays, count, maxDistance, layers, ignore, hitEntities, hitValues, hits))
}

#undef SAGA_PHYSICS_CALLBACK_BODY

} // namespace SagaEngine::Scripting
