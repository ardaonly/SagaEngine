// SPDX-License-Identifier: MPL-2.0
/// @file WorldStateScriptWorld.cpp
/// @brief Implements the script world over Simulation::WorldState.

#include <SagaEngine/Scripting/WorldStateScriptWorld.hpp>

#include "SagaShared/Diagnostics/DiagnosticCategory.hpp"
#include "SagaShared/Diagnostics/DiagnosticSeverity.hpp"
#include "SagaShared/Diagnostics/DiagnosticSource.hpp"

#include "SagaEngine/ECS/Components/EntityStateComponent.h"
#include "SagaEngine/ECS/Components/LightComponents.h"
#include "SagaEngine/ECS/Components/TintComponent.h"
#include "SagaEngine/ECS/Components/TransformComponent.h"
#include "SagaEngine/ECS/StandardComponents.h"

#include <algorithm>
#include <cmath>
#include <string>
#include <utility>

namespace SagaEngine::Scripting
{

namespace
{

using ECS::DirectionalLightComponent;
using ECS::EntityStateComponent;
using ECS::LocalLightComponent;
using ECS::TintComponent;
using ECS::TransformComponent;

[[nodiscard]] ScriptDiagnostic MakeDiagnostic(
    std::string code,
    std::string title,
    std::string message)
{
    ScriptDiagnostic diagnostic;
    diagnostic.diagnostic.severity =
        SagaShared::Diagnostics::DiagnosticSeverity::Error;
    diagnostic.diagnostic.category =
        SagaShared::Diagnostics::DiagnosticCategory::Script;
    diagnostic.diagnostic.source =
        SagaShared::Diagnostics::DiagnosticSource::Runtime;
    diagnostic.diagnostic.code.value = std::move(code);
    diagnostic.diagnostic.title = std::move(title);
    diagnostic.diagnostic.message = std::move(message);
    return diagnostic;
}

/// A failed result of type R carrying the invalid-handle diagnostic.
template <typename R = ScriptHostOperationResult>
[[nodiscard]] R InvalidEntity(ScriptEntityHandle entity, std::string operation)
{
    R result;
    auto diagnostic = MakeDiagnostic(
        ScriptHostDiagnostics::InvalidEntityHandle,
        "Invalid script entity handle",
        "Script world operation received an invalid entity handle.");
    diagnostic.metadata["entityHandle"] = std::to_string(entity.value);
    diagnostic.metadata["operation"] = std::move(operation);
    result.diagnostics.push_back(std::move(diagnostic));
    return result;
}

[[nodiscard]] bool Finite(const ScriptVector3& value) noexcept
{
    return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z);
}

[[nodiscard]] ScriptHostOperationResult Succeeded(bool succeeded = true)
{
    ScriptHostOperationResult result;
    result.succeeded = succeeded;
    return result;
}

} // namespace

WorldStateScriptWorld::WorldStateScriptWorld(Simulation::WorldState& world)
    : world_(world)
{
    ECS::EnsureStandardComponentsRegistered();
}

ScriptEntityHandle WorldStateScriptWorld::AddEntity(std::string stableId, std::string name)
{
    const auto ecs = world_.CreateEntity();
    world_.AddComponent<TransformComponent>(ecs.id);
    world_.AddComponent<EntityStateComponent>(ecs.id);
    world_.AddComponent<TintComponent>(ecs.id);
    return Bind({ecs, std::move(stableId), std::move(name)});
}

ScriptEntityHandle WorldStateScriptWorld::Bind(EntityBinding binding)
{
    const ScriptEntityHandle handle{entities_.size() + 1};
    auto [slot, inserted] = byStableId_.try_emplace(binding.stableId, handle);
    if (!inserted && !Live(slot->second)) slot->second = handle;
    // a replica can get its script handle after all the components already arrived
    queryResult_.reset();
    byEcsId_.insert_or_assign(binding.ecs.id, handle);
    entities_.push_back(std::move(binding));
    return handle;
}

ScriptEntityHandle WorldStateScriptWorld::BindReplica(
    ECS::EntityHandle entity, std::string stableId, std::string name)
{
    if (!world_.IsValid(entity) || stableId.empty()) return {};
    if (const auto it = byEcsId_.find(entity.id); it != byEcsId_.end())
    {
        if (const auto* existing = Live(it->second))
            return existing->replica && existing->stableId == stableId ? it->second : ScriptEntityHandle{};
    }
    if (Find(stableId).value) return {};
    return Bind({entity, std::move(stableId), std::move(name), true});
}

bool WorldStateScriptWorld::RequestUse(ScriptEntityHandle target)
{
    const auto* binding = Live(target);
    // a local copy can have the same number as a server object
    if (!useRequest_ || !binding || !binding->replica) return false;
    return useRequest_({binding->ecs.id, binding->ecs.version});
}

bool WorldStateScriptWorld::SetParent(
    const ScriptEntityHandle child, const ScriptEntityHandle parent, const ECS::ReparentMode mode)
{
    const auto c = EcsEntity(child);
    const auto p = EcsEntity(parent);
    return c && p && world_.SetParent(*c, *p, mode);
}

bool WorldStateScriptWorld::ClearParent(const ScriptEntityHandle child, const ECS::ReparentMode mode)
{
    const auto ecs = EcsEntity(child);
    return ecs && world_.ClearParent(*ecs, mode);
}

ScriptEntityHandle WorldStateScriptWorld::Parent(const ScriptEntityHandle entity) const noexcept
{
    const auto* binding = Live(entity);
    if (!binding) return {};
    const auto parent = world_.Parent(binding->ecs);
    const auto it = byEcsId_.find(parent.id);
    if (it == byEcsId_.end() || EcsEntity(it->second) != parent) return {};
    return it->second;
}

ScriptEntityHandle WorldStateScriptWorld::Find(const std::string_view stableId) const
{
    const auto found = byStableId_.find(stableId);
    return found == byStableId_.end() || Live(found->second) == nullptr
        ? ScriptEntityHandle{} : found->second;
}

std::string_view WorldStateScriptWorld::StableId(const ScriptEntityHandle entity) const noexcept
{
    if (entity.value == 0 || entity.value > entities_.size()) return {};
    return entities_[entity.value - 1].stableId;
}

std::string_view WorldStateScriptWorld::Name(const ScriptEntityHandle entity) const noexcept
{
    if (entity.value == 0 || entity.value > entities_.size()) return {};
    return entities_[entity.value - 1].name;
}

bool WorldStateScriptWorld::IsDestroyed(const ScriptEntityHandle entity) const noexcept
{
    return entity.value != 0 && entity.value <= entities_.size() && !Live(entity);
}

const WorldStateScriptWorld::EntityBinding* WorldStateScriptWorld::Live(
    const ScriptEntityHandle entity) const noexcept
{
    if (entity.value == 0 || entity.value > entities_.size()) return nullptr;
    const auto& binding = entities_[entity.value - 1];
    return world_.IsValid(binding.ecs) ? &binding : nullptr;
}

std::optional<ECS::EntityHandle> WorldStateScriptWorld::EcsEntity(
    const ScriptEntityHandle entity) const noexcept
{
    const auto* binding = Live(entity);
    return binding ? std::optional<ECS::EntityHandle>(binding->ecs) : std::nullopt;
}

bool WorldStateScriptWorld::Exists(const ScriptEntityHandle entity) const
{
    return Live(entity) != nullptr;
}

ScriptEntityPositionResult WorldStateScriptWorld::GetWorldPosition(ScriptEntityHandle entity) const
{
    const auto ecs = EcsEntity(entity);
    if (!ecs || !world_.HasComponent<TransformComponent>(*ecs))
        return InvalidEntity<ScriptEntityPositionResult>(entity, "GetWorldPosition");
    const auto position = world_.WorldTransform(*ecs)->position;
    ScriptEntityPositionResult result;
    result.position = {position.x, position.y, position.z};
    result.succeeded = true;
    return result;
}

bool WorldStateScriptWorld::HasComponents(ScriptEntityHandle entity, int mask) const
{
    const auto ecs = EcsEntity(entity);
    if (!ecs || !mask || (mask & ~ScriptAllComponents)) return false;
    return (!(mask & ScriptTransform) || world_.HasComponent<TransformComponent>(*ecs)) &&
           (!(mask & ScriptEntityState) || world_.HasComponent<EntityStateComponent>(*ecs)) &&
           (!(mask & ScriptTint) || world_.HasComponent<TintComponent>(*ecs)) &&
           (!(mask & ScriptDirectionalLight) || world_.HasComponent<DirectionalLightComponent>(*ecs)) &&
           (!(mask & ScriptLocalLight) || world_.HasComponent<LocalLightComponent>(*ecs));
}

static ECS::Query ComponentQuery(const ECS::WorldState& world, int mask)
{
    ECS::Query query(&world);
    if (mask & ScriptTransform) query.WithComponent(TransformComponent::kTypeId);
    if (mask & ScriptEntityState) query.WithComponent(EntityStateComponent::kTypeId);
    if (mask & ScriptTint) query.WithComponent(TintComponent::kTypeId);
    if (mask & ScriptDirectionalLight) query.WithComponent(DirectionalLightComponent::kTypeId);
    if (mask & ScriptLocalLight) query.WithComponent(LocalLightComponent::kTypeId);

    return query;
}

std::vector<ScriptEntityHandle> WorldStateScriptWorld::QueryInChildren(
    ScriptEntityHandle root, int mask, bool includeSelf) const
{
    const auto entity = EcsEntity(root);
    if (!entity || (mask & ~ScriptAllComponents)) return {};
    return CollectScriptQuery(ComponentQuery(world_, mask).InChildren(*entity, includeSelf));
}

std::vector<ScriptEntityHandle> WorldStateScriptWorld::QueryInParents(
    ScriptEntityHandle origin, int mask, bool includeSelf) const
{
    const auto entity = EcsEntity(origin);
    if (!entity || (mask & ~ScriptAllComponents)) return {};
    return CollectScriptQuery(ComponentQuery(world_, mask).InParents(*entity, includeSelf), true);
}

std::vector<ScriptEntityHandle> WorldStateScriptWorld::QueryComponents(int mask) const
{
    if (!mask || (mask & ~ScriptAllComponents)) return {};
    return CollectScriptQuery(ComponentQuery(world_, mask));
}

std::vector<ScriptEntityHandle> WorldStateScriptWorld::CollectScriptQuery(
    const ECS::Query& query, bool nearestFirst) const
{
    std::lock_guard lock(queryMutex_);
    if (query.Collect(queryCache_).cacheHit && queryResult_) return *queryResult_;
    queryResult_.reset();
    queryResult_ = ScriptHandles(queryCache_.Rows(), nearestFirst);
    return *queryResult_;
}

std::vector<ScriptEntityHandle> WorldStateScriptWorld::ScriptHandles(
    std::span<const ECS::EntityHandle> rows, bool nearestFirst) const
{
    std::vector<ScriptEntityHandle> result;
    result.reserve(rows.size());
    for (const auto entity : rows)
    {
        const auto it = byEcsId_.find(entity.id);
        if (it != byEcsId_.end() && EcsEntity(it->second) == entity) result.push_back(it->second);
    }
    // nearest parent can be created after the one above it
    if (!nearestFirst)
        std::sort(result.begin(), result.end(), [](auto a, auto b) { return a.value < b.value; });
    return result;
}

ScriptEntityCreateResult WorldStateScriptWorld::CreateEntity(const std::string& name)
{
    ScriptEntityCreateResult result;
    result.entity = AddEntity(FreeStableId("runtime-entity-" + std::to_string(entities_.size() + 1)), name);
    result.succeeded = true;
    if (entityCreated_) entityCreated_(result.entity);
    return result;
}

std::string WorldStateScriptWorld::FreeStableId(std::string base) const
{
    // The scene may already use the name.
    auto id = base;
    for (std::size_t suffix = 1; byStableId_.contains(id); ++suffix)
        id = base + "-" + std::to_string(suffix);
    return id;
}

ScriptEntityCreateResult WorldStateScriptWorld::CloneEntity(const ScriptEntityHandle source)
{
    return CopyTrees(source, 1, false, nullptr);
}

ScriptEntityCreateResult WorldStateScriptWorld::CloneBatch(
    const ScriptEntityHandle source, const int count, const bool visual, int& width)
{
    width = 0;
    if (count < 1 || count > 16 - bornThisStep_) return {};
    return CopyTrees(source, count, visual, &width);
}

ScriptEntityCreateResult WorldStateScriptWorld::CopyTrees(
    const ScriptEntityHandle source, const int count, const bool visual, int* width)
{
    if (Live(source) == nullptr) return InvalidEntity<ScriptEntityCreateResult>(source, "CloneEntity");
    // keep the parent index so we don't search the whole scene for every copy
    struct Source
    {
        ScriptEntityHandle entity;
        std::size_t parentIndex;
    };
    std::vector<Source> originals{{source, 0}};
    for (std::size_t next = 0; next < originals.size(); ++next)
    {
        const auto ecs = entities_[originals[next].entity.value - 1].ecs;
        for (const auto child : ScriptHandles(world_.Children(ecs)))
        {
            if (width != nullptr && originals.size() >= 512U / static_cast<std::size_t>(count)) return {};
            originals.push_back({child, next});
        }
    }

    if (width != nullptr)
    {
        const auto nodes = originals.size() * static_cast<std::size_t>(count);
        std::erase_if(packageNodes_, [this](auto item) { return IsDestroyed(item); });
        if (packageNodes_.size() + nodes > 512 || packageSlots_ + nodes > 8192) return {};
        packageSlots_ += nodes;
        bornThisStep_ += count;
        *width = static_cast<int>(originals.size());
    }

    std::vector<ScriptEntityHandle> copies;
    copies.reserve(originals.size());
    ScriptEntityHandle first{};
    for (int instance = 0; instance < count; ++instance)
    {
        copies.clear();
        for (const auto& item : originals)
        {
            const auto original = item.entity;
            const auto& binding = entities_[original.value - 1];
            auto id = FreeStableId(binding.stableId + "-copy-" + std::to_string(entities_.size() + 1));
            auto name = binding.name;  // AddEntity may move the bindings.
            const auto copy = AddEntity(std::move(id), std::move(name));
            CopyComponent<TransformComponent>(original, copy);
            CopyComponent<EntityStateComponent>(original, copy);
            CopyComponent<TintComponent>(original, copy);
            entities_[copy.value - 1].visualCopy = visual;
            if (!visual)
            {
                CopyComponent<DirectionalLightComponent>(original, copy);
                CopyComponent<LocalLightComponent>(original, copy);
            }
            if (width != nullptr) packageNodes_.push_back(copy);
            copies.push_back(copy);
        }
        // The copy sits next to the original; the children keep their places.
        for (std::size_t index = 0; index < copies.size(); ++index)
        {
            const auto parent = index == 0 ? Parent(source) : copies[originals[index].parentIndex];
            if (parent.IsValid()) (void)SetParent(copies[index], parent);
        }
        if (entityCloned_)
            for (std::size_t index = 0; index < copies.size(); ++index)
                entityCloned_(originals[index].entity, copies[index]);

        if (instance == 0) first = copies.front();
    }

    ScriptEntityCreateResult result;
    result.entity = first;
    result.succeeded = true;
    return result;
}

ScriptEntityCreateResult WorldStateScriptWorld::FindEntity(const std::string& stableId) const
{
    ScriptEntityCreateResult result;
    result.entity = Find(stableId);
    result.succeeded = result.entity.IsValid();
    return result;
}

ScriptHostOperationResult WorldStateScriptWorld::DestroyEntity(const ScriptEntityHandle entity)
{
    const auto ecs = EcsEntity(entity);
    if (!ecs || !world_.DestroySubtree(*ecs)) return InvalidEntity(entity, "DestroyEntity");
    return Succeeded();
}

// ── Transform ──────────────────────────────────────────────────────────────

ScriptHostOperationResult WorldStateScriptWorld::SetPosition(
    const ScriptEntityHandle entity, const ScriptVector3 position)
{
    auto* transform = Get<TransformComponent>(entity);
    if (transform == nullptr) return InvalidEntity(entity, "SetPosition");
    if (!Finite(position)) return {};
    auto next = *transform;
    next.transform.position = {position.x, position.y, position.z};
    next.MarkPositionDirty();
    return Succeeded(Set(entity, next));
}

ScriptEntityPositionResult WorldStateScriptWorld::GetPosition(const ScriptEntityHandle entity) const
{
    const auto* transform = Get<TransformComponent>(entity);
    if (transform == nullptr) return InvalidEntity<ScriptEntityPositionResult>(entity, "GetPosition");
    ScriptEntityPositionResult result;
    const auto& position = transform->transform.position;
    result.position = {position.x, position.y, position.z};
    result.succeeded = true;
    return result;
}

ScriptHostOperationResult WorldStateScriptWorld::SetRotation(
    const ScriptEntityHandle entity, const ScriptQuaternion rotation)
{
    auto* transform = Get<TransformComponent>(entity);
    if (transform == nullptr) return InvalidEntity(entity, "SetRotation");
    auto next = *transform;
    next.transform.rotation = {rotation.x, rotation.y, rotation.z, rotation.w};
    next.MarkRotationDirty();
    return Succeeded(Set(entity, next));
}

ScriptEntityRotationResult WorldStateScriptWorld::GetRotation(const ScriptEntityHandle entity) const
{
    const auto* transform = Get<TransformComponent>(entity);
    if (transform == nullptr) return InvalidEntity<ScriptEntityRotationResult>(entity, "GetRotation");
    ScriptEntityRotationResult result;
    const auto& rotation = transform->transform.rotation;
    result.rotation = {rotation.x, rotation.y, rotation.z, rotation.w};
    result.succeeded = true;
    return result;
}

ScriptHostOperationResult WorldStateScriptWorld::SetScale(
    const ScriptEntityHandle entity, const ScriptVector3 scale)
{
    auto* transform = Get<TransformComponent>(entity);
    if (transform == nullptr) return InvalidEntity(entity, "SetScale");
    auto next = *transform;
    next.transform.scale = {scale.x, scale.y, scale.z};
    next.MarkScaleDirty();
    return Succeeded(Set(entity, next));
}

ScriptEntityVector3Result WorldStateScriptWorld::GetScale(const ScriptEntityHandle entity) const
{
    const auto* transform = Get<TransformComponent>(entity);
    if (transform == nullptr) return InvalidEntity<ScriptEntityVector3Result>(entity, "GetScale");
    ScriptEntityVector3Result result;
    const auto& scale = transform->transform.scale;
    result.value = {scale.x, scale.y, scale.z};
    result.succeeded = true;
    return result;
}

// ── State and tint ─────────────────────────────────────────────────────────

ScriptHostOperationResult WorldStateScriptWorld::SetActive(
    const ScriptEntityHandle entity, const bool active)
{
    auto* state = Get<EntityStateComponent>(entity);
    if (state == nullptr) return InvalidEntity(entity, "SetActive");
    auto next = *state;
    next.active = active;
    return Succeeded(Set(entity, next));
}

ScriptStateBoolResult WorldStateScriptWorld::GetActive(const ScriptEntityHandle entity) const
{
    const auto* state = Get<EntityStateComponent>(entity);
    if (state == nullptr) return InvalidEntity<ScriptStateBoolResult>(entity, "GetActive");
    ScriptStateBoolResult result;
    result.value = state->active;
    result.succeeded = true;
    return result;
}

ScriptHostOperationResult WorldStateScriptWorld::SetVisible(
    const ScriptEntityHandle entity, const bool visible)
{
    auto* state = Get<EntityStateComponent>(entity);
    if (state == nullptr) return InvalidEntity(entity, "SetVisible");
    auto next = *state;
    next.visible = visible;
    return Succeeded(Set(entity, next));
}

ScriptStateBoolResult WorldStateScriptWorld::GetVisible(const ScriptEntityHandle entity) const
{
    const auto* state = Get<EntityStateComponent>(entity);
    if (state == nullptr) return InvalidEntity<ScriptStateBoolResult>(entity, "GetVisible");
    ScriptStateBoolResult result;
    result.value = state->visible;
    result.succeeded = true;
    return result;
}

ScriptStateBoolResult WorldStateScriptWorld::GetActiveInHierarchy(ScriptEntityHandle entity) const
{
    const auto ecs = EcsEntity(entity);
    if (!ecs) return InvalidEntity<ScriptStateBoolResult>(entity, "GetActiveInHierarchy");
    ScriptStateBoolResult result;
    result.value = world_.StateInHierarchy(*ecs).active;
    result.succeeded = true;
    return result;
}

ScriptStateBoolResult WorldStateScriptWorld::GetVisibleInHierarchy(ScriptEntityHandle entity) const
{
    const auto ecs = EcsEntity(entity);
    if (!ecs) return InvalidEntity<ScriptStateBoolResult>(entity, "GetVisibleInHierarchy");
    ScriptStateBoolResult result;
    result.value = world_.StateInHierarchy(*ecs).visible;
    result.succeeded = true;
    return result;
}

ScriptHostOperationResult WorldStateScriptWorld::SetColor(
    const ScriptEntityHandle entity, const ScriptColor color)
{
    auto* tint = Get<TintComponent>(entity);
    if (tint == nullptr) return InvalidEntity(entity, "SetColor");
    auto next = *tint;
    next.rgba = {color.r, color.g, color.b, color.a};
    return Succeeded(Set(entity, next));
}

ScriptEntityColorResult WorldStateScriptWorld::GetColor(const ScriptEntityHandle entity) const
{
    const auto* tint = Get<TintComponent>(entity);
    if (tint == nullptr) return InvalidEntity<ScriptEntityColorResult>(entity, "GetColor");
    ScriptEntityColorResult result;
    result.color = {tint->rgba[0], tint->rgba[1], tint->rgba[2], tint->rgba[3]};
    result.succeeded = true;
    return result;
}

// ── Physics ────────────────────────────────────────────────────────────────

ScriptHostOperationResult WorldStateScriptWorld::SetPhysicsVector(
    const ScriptEntityHandle entity, const ScriptPhysicsVector kind, const ScriptVector3 value)
{
    if (Live(entity) == nullptr) return InvalidEntity(entity, "SetPhysicsVector");
    if (physics_ == nullptr || !Finite(value)) return {};
    return Succeeded(physics_->SetVector(entity, kind, value));
}

ScriptEntityVector3Result WorldStateScriptWorld::GetPhysicsVector(
    const ScriptEntityHandle entity, const ScriptPhysicsVector kind) const
{
    if (Live(entity) == nullptr)
        return InvalidEntity<ScriptEntityVector3Result>(entity, "GetPhysicsVector");
    ScriptEntityVector3Result result;
    if (physics_ == nullptr) return result;
    const auto value = physics_->GetVector(entity, kind);
    if (!value) return result;
    result.value = *value;
    result.succeeded = true;
    return result;
}

ScriptHostOperationResult WorldStateScriptWorld::ApplyForce(
    const ScriptEntityHandle entity, const ScriptForceMode mode, const ScriptVector3 value)
{
    if (Live(entity) == nullptr) return InvalidEntity(entity, "ApplyForce");
    if (physics_ == nullptr || !Finite(value)) return {};
    return Succeeded(physics_->ApplyForce(entity, mode, value));
}

ScriptRaycastResult WorldStateScriptWorld::Raycast(const ScriptVector3 origin,
    const ScriptVector3 direction, const float maxDistance, const ScriptEntityHandle ignore) const
{
    return RaycastLayers(origin, direction, maxDistance, ignore, ~0U);
}

ScriptRaycastResult WorldStateScriptWorld::RaycastLayers(const ScriptVector3 origin,
    const ScriptVector3 direction, const float maxDistance, const ScriptEntityHandle ignore,
    const std::uint32_t layers) const
{
    ScriptRaycastResult result;
    if (physics_ == nullptr || !Finite(origin) || !Finite(direction) ||
        !(maxDistance > 0.0F) || direction.x * direction.x + direction.y * direction.y +
            direction.z * direction.z < 1.0e-12F) return result;
    // A destroyed or unknown entity to ignore means nothing is skipped.
    const auto skipped = Live(ignore) != nullptr ? ignore : ScriptEntityHandle{};
    result.succeeded = true;
    const auto hit = layers == ~0U
        ? physics_->Raycast(origin, direction, maxDistance, skipped)
        : physics_->RaycastLayers(origin, direction, maxDistance, skipped, layers);
    if (!hit) return result;
    result.hit = true;
    result.entity = hit->entity;
    result.point = hit->point;
    result.normal = hit->normal;
    result.distance = hit->distance;
    return result;
}

ScriptHostOperationResult WorldStateScriptWorld::SetBodySetting(
    const ScriptEntityHandle entity, const ScriptBodySetting setting, const double value)
{
    if (Live(entity) == nullptr) return InvalidEntity(entity, "SetBodySetting");
    if (physics_ == nullptr || !std::isfinite(value)) return {};
    switch (setting)
    {
    case ScriptBodySetting::GravityScale:
        break;
    case ScriptBodySetting::Frozen:
    case ScriptBodySetting::Asleep:
        if (value != 0.0 && value != 1.0) return {};
        break;
    case ScriptBodySetting::Layers:
    case ScriptBodySetting::CollidesWith:
        if (value < 0.0 || value > 4294967295.0 || value != std::floor(value)) return {};
        break;
    default:
        return {};  // Mass and Grounded are read only.
    }
    return Succeeded(physics_->SetBodySetting(entity, setting, value));
}

ScriptBodySettingResult WorldStateScriptWorld::GetBodySetting(
    const ScriptEntityHandle entity, const ScriptBodySetting setting) const
{
    if (Live(entity) == nullptr)
        return InvalidEntity<ScriptBodySettingResult>(entity, "GetBodySetting");
    ScriptBodySettingResult result;
    if (physics_ == nullptr) return result;
    const auto value = physics_->GetBodySetting(entity, setting);
    if (!value || !std::isfinite(*value)) return result;
    result.value = *value;
    result.succeeded = true;
    return result;
}

ScriptHostOperationResult WorldStateScriptWorld::ApplyForceAtPoint(const ScriptEntityHandle entity,
    const ScriptForceMode mode, const ScriptVector3 value, const ScriptVector3 point)
{
    if (Live(entity) == nullptr) return InvalidEntity(entity, "ApplyForceAtPoint");
    if (physics_ == nullptr || mode == ScriptForceMode::Torque || !Finite(value) || !Finite(point))
        return {};
    return Succeeded(physics_->ApplyForceAtPoint(entity, mode, value, point));
}

ScriptEntityListResult WorldStateScriptWorld::OverlapSphere(const ScriptVector3 centre,
    const float radius, const std::uint32_t layers, const ScriptEntityHandle ignore) const
{
    ScriptEntityListResult result;
    if (physics_ == nullptr || !Finite(centre) || !std::isfinite(radius) || !(radius > 0.0F))
        return result;
    const auto skipped = Live(ignore) != nullptr ? ignore : ScriptEntityHandle{};
    auto found = physics_->OverlapSphere(centre, radius, layers, skipped);
    if (!found) return result;
    result.succeeded = true;
    for (const auto other : *found)
        if (other.value != skipped.value && Live(other) != nullptr) result.entities.push_back(other);
    return result;
}

ScriptEntityListResult WorldStateScriptWorld::Touching(const ScriptEntityHandle entity) const
{
    ScriptEntityListResult result;
    if (Live(entity) == nullptr) return InvalidEntity<ScriptEntityListResult>(entity, "Touching");
    // Without physics nothing has a collider, so nothing touches.
    result.succeeded = true;
    if (physics_ == nullptr) return result;
    for (const auto other : physics_->Touching(entity))
        if (other.value != entity.value && Live(other) != nullptr) result.entities.push_back(other);
    return result;
}

ScriptCharacterMoveResult WorldStateScriptWorld::MoveCharacter(
    const ScriptEntityHandle entity, const ScriptVector3 displacement)
{
    auto* transform = Get<TransformComponent>(entity);
    if (transform == nullptr)
        return InvalidEntity<ScriptCharacterMoveResult>(entity, "MoveCharacter");
    ScriptCharacterMoveResult result;
    if (!Finite(displacement)) return result;
    const auto& from = transform->transform.position;
    const ScriptVector3 start{from.x, from.y, from.z};
    const auto move = physics_ != nullptr
        ? physics_->MoveCharacter(entity, start, displacement) : std::nullopt;
    if (move && Finite(move->position))
    {
        result.position = move->position;
        result.groundNormal = move->groundNormal;
        result.grounded = move->grounded;
        result.hitWall = move->hitWall;
        result.hitCeiling = move->hitCeiling;
        result.crushed = move->crushed;
    }
    else
        result.position = {start.x + displacement.x, start.y + displacement.y,
                           start.z + displacement.z};
    transform->transform.position = {result.position.x, result.position.y, result.position.z};
    transform->MarkPositionDirty();
    result.succeeded = true;
    return result;
}

// ── Lights ─────────────────────────────────────────────────────────────────

ScriptHostOperationResult WorldStateScriptWorld::SetLight(
    const ScriptEntityHandle entity, const ScriptLight& light)
{
    if (Live(entity) == nullptr) return InvalidEntity(entity, "SetLight");
    const auto& c = light.color;
    if (!std::isfinite(c.r) || !std::isfinite(c.g) || !std::isfinite(c.b) ||
        c.r < 0.0F || c.g < 0.0F || c.b < 0.0F ||
        !std::isfinite(light.intensity) || light.intensity < 0.0F) return {};
    // A point or spot light takes the change before a directional light on
    // the same entity.
    if (auto* local = Get<LocalLightComponent>(entity))
    {
        if (!std::isfinite(light.range) || !(light.range > 0.0F)) return {};
        if (local->spot && (!std::isfinite(light.innerConeDegrees) ||
                !std::isfinite(light.outerConeDegrees) || light.innerConeDegrees < 0.0F ||
                light.outerConeDegrees <= light.innerConeDegrees ||
                light.outerConeDegrees >= 180.0F)) return {};
        auto next = *local;
        next.color = {c.r, c.g, c.b};
        next.intensity = light.intensity;
        next.range = light.range;
        if (next.spot)
        {
            next.innerConeDegrees = light.innerConeDegrees;
            next.outerConeDegrees = light.outerConeDegrees;
        }
        return Succeeded(Set(entity, next));
    }
    if (auto* directional = Get<DirectionalLightComponent>(entity))
    {
        auto next = *directional;
        next.color = {c.r, c.g, c.b};
        next.intensity = light.intensity;
        return Succeeded(Set(entity, next));
    }
    return {};
}

ScriptLightResult WorldStateScriptWorld::GetLight(const ScriptEntityHandle entity) const
{
    if (Live(entity) == nullptr) return InvalidEntity<ScriptLightResult>(entity, "GetLight");
    ScriptLightResult result;
    if (const auto* local = Get<LocalLightComponent>(entity))
    {
        result.light.color = {local->color[0], local->color[1], local->color[2], 1.0F};
        result.light.intensity = local->intensity;
        result.light.range = local->range;
        if (local->spot)
        {
            result.light.innerConeDegrees = local->innerConeDegrees;
            result.light.outerConeDegrees = local->outerConeDegrees;
        }
    }
    else if (const auto* directional = Get<DirectionalLightComponent>(entity))
    {
        result.light.color = {directional->color[0], directional->color[1],
                              directional->color[2], 1.0F};
        result.light.intensity = directional->intensity;
    }
    else return result;
    result.succeeded = true;
    return result;
}

} // namespace SagaEngine::Scripting
