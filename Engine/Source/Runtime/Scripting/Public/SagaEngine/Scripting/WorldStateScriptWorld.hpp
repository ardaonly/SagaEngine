// SPDX-License-Identifier: MPL-2.0
/// @file WorldStateScriptWorld.hpp
/// @brief The script world: SagaScript's view of the entities in a Simulation::WorldState.
///
/// This is the engine's one ISagaScriptWorld. Everything a script can read or
/// change about an entity lives as components in the WorldState it wraps:
///
///   - TransformComponent        position, rotation, scale
///   - EntityStateComponent      active, visible
///   - TintComponent             RGBA tint
///   - DirectionalLightComponent / LocalLightComponent   light values
///
/// The world adds a stable string id and a name to each entity, so scripts can
/// find entities by the ids a scene was authored with, and it hands out script
/// handles. Handles are issued in order, starting at 1, and are never reused:
/// the n-th entity added or created has handle n. Entities can have a parent;
/// destroying an entity destroys its children too. A destroyed entity is
/// removed from the WorldState, its handle stops working and its stable id
/// no longer finds it.
///
/// Physics calls are passed to an optional ISagaScriptPhysicsPort; without
/// one they fail.

#pragma once

#include "SagaEngine/Scripting/Namespace.hpp"
#include "SagaEngine/Scripting/ISagaScriptHost.hpp"

#include "SagaEngine/ECS/Entity.h"
#include "SagaEngine/ECS/Query.h"
#include "SagaEngine/Simulation/WorldState.h"

#include <cstddef>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace SagaEngine::Scripting
{

/// Physics behind the script world, addressed by script entity handle. The
/// world has already checked that the entity is live and the values finite.
class ISagaScriptPhysicsPort
{
public:
    virtual ~ISagaScriptPhysicsPort() = default;

    struct RayHit
    {
        ScriptEntityHandle entity;
        ScriptVector3 point{};
        ScriptVector3 normal{};
        float distance = 0.0F;
    };

    [[nodiscard]] virtual bool SetVector(
        ScriptEntityHandle entity, ScriptPhysicsVector kind, ScriptVector3 value) = 0;
    [[nodiscard]] virtual std::optional<ScriptVector3> GetVector(
        ScriptEntityHandle entity, ScriptPhysicsVector kind) = 0;
    [[nodiscard]] virtual bool ApplyForce(
        ScriptEntityHandle entity, ScriptForceMode mode, ScriptVector3 value) = 0;
    /// `ignore` is invalid when no entity is skipped.
    [[nodiscard]] virtual std::optional<RayHit> Raycast(ScriptVector3 origin,
        ScriptVector3 direction, float maxDistance, ScriptEntityHandle ignore) = 0;
    /// Entities whose collider touches `entity`'s collider now; empty when
    /// it has no collider.
    [[nodiscard]] virtual std::vector<ScriptEntityHandle> Touching(ScriptEntityHandle /*entity*/)
    { return {}; }

    struct CharacterMove
    {
        ScriptVector3 position{};
        ScriptVector3 groundNormal{0.0F, 1.0F, 0.0F};
        bool grounded = false;
        bool hitWall = false;
        bool hitCeiling = false;
        bool crushed = false;
    };
    /// Moves `entity`, standing at `position`, by `displacement` without
    /// passing through solid colliders. Nothing when physics cannot move it,
    /// and the entity then moves freely.
    [[nodiscard]] virtual std::optional<CharacterMove> MoveCharacter(ScriptEntityHandle /*entity*/,
        ScriptVector3 /*position*/, ScriptVector3 /*displacement*/)
    { return std::nullopt; }

    // Settings, forces at a point and layer queries. Without them the
    // physics package's settings and overlap calls fail.

    /// False without a body, for a value the body cannot take, and for the
    /// read-only settings.
    [[nodiscard]] virtual bool SetBodySetting(
        ScriptEntityHandle /*entity*/, ScriptBodySetting /*setting*/, double /*value*/)
    { return false; }
    [[nodiscard]] virtual std::optional<double> GetBodySetting(
        ScriptEntityHandle /*entity*/, ScriptBodySetting /*setting*/)
    { return std::nullopt; }
    /// `mode` is Force or Impulse.
    [[nodiscard]] virtual bool ApplyForceAtPoint(ScriptEntityHandle /*entity*/,
        ScriptForceMode /*mode*/, ScriptVector3 /*value*/, ScriptVector3 /*point*/)
    { return false; }
    /// Nothing when the port cannot answer; an empty list when nothing overlaps.
    [[nodiscard]] virtual std::optional<std::vector<ScriptEntityHandle>> OverlapSphere(
        ScriptVector3 /*centre*/, float /*radius*/, std::uint32_t /*layers*/,
        ScriptEntityHandle /*ignore*/)
    { return std::nullopt; }
    /// Like Raycast, seeing only colliders on the layers in `layers`.
    [[nodiscard]] virtual std::optional<RayHit> RaycastLayers(ScriptVector3 origin,
        ScriptVector3 direction, float maxDistance, ScriptEntityHandle ignore, std::uint32_t layers)
    { return layers == ~0U ? Raycast(origin, direction, maxDistance, ignore) : std::nullopt; }
};

class WorldStateScriptWorld final : public ISagaScriptWorld
{
public:
    /// Registers the standard components the world uses, if needed.
    explicit WorldStateScriptWorld(Simulation::WorldState& world);

    // ── Entities ───────────────────────────────────────────────────────────

    /// Adds an entity with default transform, state and tint components and
    /// returns its handle. A new binding can replace a destroyed one.
    /// If the existing binding is live it keeps the stable ID.
    ScriptEntityHandle AddEntity(std::string stableId, std::string name);

    /// Expose an existing client replica without spawning or overwriting its components.
    [[nodiscard]] ScriptEntityHandle BindReplica(ECS::EntityHandle entity, std::string stableId, std::string name);
    using UseRequestHandler = std::function<bool(ECS::EntityKey)>;
    void SetUseRequestHandler(UseRequestHandler handler) { useRequest_ = std::move(handler); }
    [[nodiscard]] bool RequestUse(ScriptEntityHandle target) override;

    /// Link live entities in the ECS hierarchy. Cycles are rejected.
    bool SetParent(ScriptEntityHandle child, ScriptEntityHandle parent,
                   ECS::ReparentMode mode = ECS::ReparentMode::KeepLocal);
    bool ClearParent(ScriptEntityHandle child,
                     ECS::ReparentMode mode = ECS::ReparentMode::KeepLocal);
    /// Returns an invalid handle if the parent has no live script binding.
    [[nodiscard]] ScriptEntityHandle Parent(ScriptEntityHandle entity) const noexcept override;
    [[nodiscard]] ScriptEntityPositionResult GetWorldPosition(ScriptEntityHandle entity) const override;
    [[nodiscard]] bool HasComponents(ScriptEntityHandle entity, int mask) const override;
    [[nodiscard]] std::vector<ScriptEntityHandle> QueryComponents(int mask) const override;
    [[nodiscard]] std::vector<ScriptEntityHandle> QueryInChildren(
        ScriptEntityHandle root, int mask, bool includeSelf) const override;
    [[nodiscard]] std::vector<ScriptEntityHandle> QueryInParents(
        ScriptEntityHandle origin, int mask, bool includeSelf) const override;

    /// Called after each entity a script creates, with its handle.
    void SetEntityCreatedListener(std::function<void(ScriptEntityHandle)> listener)
    { entityCreated_ = std::move(listener); }
    /// Called after a clone for each entity it copied, parents first, with
    /// the original and its copy.
    void SetEntityClonedListener(
        std::function<void(ScriptEntityHandle original, ScriptEntityHandle copy)> listener)
    { entityCloned_ = std::move(listener); }

    /// Number of handles issued so far, destroyed entities included.
    [[nodiscard]] std::size_t HandleCount() const noexcept { return entities_.size(); }

    /// Handle of the live entity with a stable id; invalid when the id is
    /// unknown or its entity was destroyed.
    [[nodiscard]] ScriptEntityHandle Find(std::string_view stableId) const;

    /// Stable id of a handle, destroyed entities included; empty for an
    /// unknown handle.
    [[nodiscard]] std::string_view StableId(ScriptEntityHandle entity) const noexcept;
    /// Name given when the entity was added or created; empty for an unknown handle.
    [[nodiscard]] std::string_view Name(ScriptEntityHandle entity) const noexcept;

    [[nodiscard]] bool IsDestroyed(ScriptEntityHandle entity) const noexcept;

    /// WorldState entity of a live handle.
    [[nodiscard]] std::optional<ECS::EntityHandle> EcsEntity(
        ScriptEntityHandle entity) const noexcept;

    /// Component of a live entity, or nullptr.
    template <typename T>
    [[nodiscard]] const T* Get(ScriptEntityHandle entity) const
    {
        const auto ecs = EcsEntity(entity);
        return ecs ? world_.GetComponent<T>(ecs->id) : nullptr;
    }
    template <typename T>
    [[nodiscard]] T* Get(ScriptEntityHandle entity)
    {
        const auto ecs = EcsEntity(entity);
        return ecs ? world_.GetComponent<T>(ecs->id) : nullptr;
    }
    /// Adds or replaces a component on a live entity; false when it is not live.
    template <typename T>
    bool Set(ScriptEntityHandle entity, const T& component)
    {
        const auto ecs = EcsEntity(entity);
        if (!ecs) return false;
        world_.AddComponent<T>(ecs->id, component);
        return true;
    }

    [[nodiscard]] Simulation::WorldState& State() noexcept { return world_; }
    [[nodiscard]] const Simulation::WorldState& State() const noexcept { return world_; }

    void AttachPhysics(ISagaScriptPhysicsPort* physics) noexcept { physics_ = physics; }

    /// What an entity is saying, for the speech bubble over it.
    struct Speech
    {
        std::string text;
        double seconds = 0;         ///< Zero: until the entity says something else.
        std::uint64_t revision = 0; ///< New for each line, so saying it again starts it over.
    };
    static constexpr std::size_t kMaxSpeechBytes = 300;
    /// Null when a live entity says nothing, and for any other handle.
    [[nodiscard]] const Speech* SpeechOf(ScriptEntityHandle entity) const noexcept;

    // ── ISagaScriptWorld ───────────────────────────────────────────────────

    /// Uses "runtime-entity-<handle>" with a suffix on collision.
    [[nodiscard]] ScriptEntityCreateResult CreateEntity(const std::string& name) override;
    [[nodiscard]] ScriptEntityCreateResult FindEntity(const std::string& stableId) const override;
    /// Copies the entity and its live descendants with every component the
    /// world keeps. Each copy gets the id "<original id>-copy-<handle>".
    [[nodiscard]] ScriptEntityCreateResult CloneEntity(ScriptEntityHandle source) override;
    /// Removes the entity and all its descendants from the WorldState and
    /// invalidates their handles.
    [[nodiscard]] ScriptHostOperationResult DestroyEntity(ScriptEntityHandle entity) override;
    [[nodiscard]] bool Exists(ScriptEntityHandle entity) const override;

    [[nodiscard]] ScriptHostOperationResult SetPosition(
        ScriptEntityHandle entity, ScriptVector3 position) override;
    [[nodiscard]] ScriptEntityPositionResult GetPosition(ScriptEntityHandle entity) const override;
    [[nodiscard]] ScriptHostOperationResult SetRotation(
        ScriptEntityHandle entity, ScriptQuaternion rotation) override;
    [[nodiscard]] ScriptEntityRotationResult GetRotation(ScriptEntityHandle entity) const override;
    [[nodiscard]] ScriptHostOperationResult SetScale(
        ScriptEntityHandle entity, ScriptVector3 scale) override;
    [[nodiscard]] ScriptEntityVector3Result GetScale(ScriptEntityHandle entity) const override;

    [[nodiscard]] ScriptHostOperationResult SetActive(ScriptEntityHandle entity, bool active) override;
    [[nodiscard]] ScriptStateBoolResult GetActive(ScriptEntityHandle entity) const override;
    [[nodiscard]] ScriptHostOperationResult SetVisible(ScriptEntityHandle entity, bool visible) override;
    [[nodiscard]] ScriptStateBoolResult GetVisible(ScriptEntityHandle entity) const override;
    [[nodiscard]] ScriptStateBoolResult GetActiveInHierarchy(ScriptEntityHandle entity) const override;
    [[nodiscard]] ScriptStateBoolResult GetVisibleInHierarchy(ScriptEntityHandle entity) const override;
    [[nodiscard]] ScriptHostOperationResult SetColor(ScriptEntityHandle entity, ScriptColor color) override;
    [[nodiscard]] ScriptEntityColorResult GetColor(ScriptEntityHandle entity) const override;
    /// Keeps at most kMaxSpeechBytes of the text, cut at a whole character.
    [[nodiscard]] ScriptHostOperationResult SetSpeech(
        ScriptEntityHandle entity, const std::string& text, double seconds) override;

    [[nodiscard]] ScriptHostOperationResult SetPhysicsVector(ScriptEntityHandle entity,
        ScriptPhysicsVector kind, ScriptVector3 value) override;
    [[nodiscard]] ScriptEntityVector3Result GetPhysicsVector(
        ScriptEntityHandle entity, ScriptPhysicsVector kind) const override;
    [[nodiscard]] ScriptHostOperationResult ApplyForce(ScriptEntityHandle entity,
        ScriptForceMode mode, ScriptVector3 value) override;
    [[nodiscard]] ScriptRaycastResult Raycast(ScriptVector3 origin, ScriptVector3 direction,
        float maxDistance, ScriptEntityHandle ignore) const override;
    [[nodiscard]] ScriptEntityListResult Touching(ScriptEntityHandle entity) const override;
    [[nodiscard]] ScriptCharacterMoveResult MoveCharacter(ScriptEntityHandle entity,
        ScriptVector3 displacement) override;
    [[nodiscard]] ScriptHostOperationResult SetBodySetting(
        ScriptEntityHandle entity, ScriptBodySetting setting, double value) override;
    [[nodiscard]] ScriptBodySettingResult GetBodySetting(
        ScriptEntityHandle entity, ScriptBodySetting setting) const override;
    [[nodiscard]] ScriptHostOperationResult ApplyForceAtPoint(ScriptEntityHandle entity,
        ScriptForceMode mode, ScriptVector3 value, ScriptVector3 point) override;
    [[nodiscard]] ScriptEntityListResult OverlapSphere(ScriptVector3 centre, float radius,
        std::uint32_t layers, ScriptEntityHandle ignore) const override;
    [[nodiscard]] ScriptRaycastResult RaycastLayers(ScriptVector3 origin, ScriptVector3 direction,
        float maxDistance, ScriptEntityHandle ignore, std::uint32_t layers) const override;

    [[nodiscard]] ScriptHostOperationResult SetLight(
        ScriptEntityHandle entity, const ScriptLight& light) override;
    [[nodiscard]] ScriptLightResult GetLight(ScriptEntityHandle entity) const override;

private:
    [[nodiscard]] std::vector<ScriptEntityHandle> CollectScriptQuery(
        const ECS::Query& query, bool nearestFirst = false) const;
    [[nodiscard]] std::vector<ScriptEntityHandle> ScriptHandles(
        std::span<const ECS::EntityHandle> rows, bool nearestFirst = false) const;
    struct EntityBinding
    {
        ECS::EntityHandle ecs;
        std::string stableId;
        std::string name;
        bool replica = false;
    };

    ScriptEntityHandle Bind(EntityBinding binding);
    UseRequestHandler useRequest_;

    /// A stable id no entity has yet, built from `base`.
    [[nodiscard]] std::string FreeStableId(std::string base) const;
    template <typename T>
    void CopyComponent(ScriptEntityHandle from, ScriptEntityHandle to)
    {
        if (const auto* component = Get<T>(from)) (void)Set(to, T{*component});
    }

    [[nodiscard]] const EntityBinding* Live(ScriptEntityHandle entity) const noexcept;

    Simulation::WorldState& world_;
    mutable std::mutex queryMutex_;
    mutable ECS::QueryCache queryCache_;
    mutable std::optional<std::vector<ScriptEntityHandle>> queryResult_;
    std::vector<EntityBinding> entities_;  ///< Index is handle value - 1.
    std::unordered_map<ECS::EntityId, ScriptEntityHandle> byEcsId_;
    std::map<std::string, ScriptEntityHandle, std::less<>> byStableId_;
    std::function<void(ScriptEntityHandle)> entityCreated_;
    std::function<void(ScriptEntityHandle, ScriptEntityHandle)> entityCloned_;
    ISagaScriptPhysicsPort* physics_ = nullptr;
    std::unordered_map<std::uint64_t, Speech> speech_;  ///< By handle value.
    std::uint64_t speechRevision_ = 0;
};

} // namespace SagaEngine::Scripting
