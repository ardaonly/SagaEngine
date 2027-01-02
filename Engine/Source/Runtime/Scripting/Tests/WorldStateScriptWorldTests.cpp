// SPDX-License-Identifier: MPL-2.0

#include "SagaEngine/Scripting/WorldStateScriptWorld.hpp"

#include "SagaEngine/ECS/Components/EntityStateComponent.h"
#include "SagaEngine/ECS/Components/LightComponents.h"
#include "SagaEngine/ECS/Components/TintComponent.h"
#include "SagaEngine/ECS/Components/TransformComponent.h"
#include "SagaEngine/ECS/ComponentRegistry.h"
#include "SagaEngine/Simulation/WorldState.h"

#include <gtest/gtest.h>

#include <cmath>
#include <limits>
#include <optional>
#include <vector>

namespace SagaEngine::Scripting
{
namespace
{

class RecordingPhysics final : public ISagaScriptPhysicsPort
{
public:
    bool SetVector(ScriptEntityHandle entity, ScriptPhysicsVector, ScriptVector3 value) override
    {
        last = entity;
        velocity = value;
        return true;
    }
    std::optional<ScriptVector3> GetVector(ScriptEntityHandle, ScriptPhysicsVector) override
    { return velocity; }
    bool ApplyForce(ScriptEntityHandle entity, ScriptForceMode, ScriptVector3) override
    {
        last = entity;
        return true;
    }
    std::optional<RayHit> Raycast(ScriptVector3, ScriptVector3, float, ScriptEntityHandle ignore) override
    {
        ignored = ignore;
        return RayHit{ScriptEntityHandle{1}, {}, {0.0F, 1.0F, 0.0F}, 2.0F};
    }
    std::vector<ScriptEntityHandle> Touching(ScriptEntityHandle entity) override
    {
        last = entity;
        return touching;
    }
    std::optional<CharacterMove> MoveCharacter(ScriptEntityHandle entity, ScriptVector3 position,
                                               ScriptVector3 displacement) override
    {
        last = entity;
        from = position;
        // A floor at y = 0 stops the fall.
        CharacterMove move;
        move.position = {position.x + displacement.x, position.y + displacement.y,
                         position.z + displacement.z};
        if (move.position.y <= 0.0F) { move.position.y = 0.0F; move.grounded = true; }
        return move;
    }

    ScriptEntityHandle last;
    ScriptEntityHandle ignored{99};
    ScriptVector3 velocity{};
    ScriptVector3 from{};
    std::vector<ScriptEntityHandle> touching;
};

TEST(WorldStateScriptWorldTests, UseRequestsOnlyTargetTheBoundReplicaLifetime)
{
    Simulation::WorldState state, unrelated;
    WorldStateScriptWorld world(state);
    const auto local = world.AddEntity("local", "Local");
    const auto first = state.CreateEntity();
    const auto before = state.Hash();
    const auto door = world.BindReplica(first, "door", "Door");
    ASSERT_NE(door.value, 0u);
    EXPECT_EQ(state.Hash(), before);
    EXPECT_EQ(world.BindReplica(first, "door", "Door").value, door.value);
    EXPECT_EQ(world.BindReplica(first, "other", "Other").value, 0u);
    EXPECT_EQ(world.BindReplica(unrelated.CreateEntity(), "foreign", "Other").value, 0u);
    EXPECT_EQ(world.BindReplica(*world.EcsEntity(local), "local", "Local").value, 0u);
    EXPECT_FALSE(world.RequestUse(door));
    std::vector<ECS::EntityKey> sent;
    world.SetUseRequestHandler([&](ECS::EntityKey key) { sent.push_back(key); return true; });
    EXPECT_FALSE(world.RequestUse(local));
    ASSERT_TRUE(world.RequestUse(door));
    ASSERT_TRUE(state.DestroyEntity(first));
    const auto next = state.CreateEntity();
    ASSERT_EQ(first.id, next.id);
    EXPECT_FALSE(world.RequestUse(door));
    EXPECT_EQ(world.BindReplica(next, "local", "Other").value, 0u);
    const auto replacement = world.BindReplica(next, "door", "Replacement");
    ASSERT_NE(door.value, replacement.value);
    ASSERT_TRUE(world.RequestUse(replacement));
    ASSERT_EQ(sent.size(), 2u);
    EXPECT_EQ(sent[0].id, first.id);
    EXPECT_EQ(sent[0].version, first.version);
    EXPECT_EQ(sent[1].version, next.version);
    world.SetUseRequestHandler({});
    EXPECT_FALSE(world.RequestUse(replacement));
}

TEST(WorldStateScriptWorldTests, ScriptWritesReportOnlyChangesToLiveComponents)
{
    Simulation::WorldState state;
    WorldStateScriptWorld world(state);
    const auto door = world.AddEntity("door", "Door");
    const auto entity = *world.EcsEntity(door);
    const auto cursor = state.Changes();
    std::vector<ECS::ComponentTypeId> changed;
    ASSERT_NE(state.Observers().RegisterGlobal(ECS::ComponentEvent::Modified,
        [&](ECS::EntityId id, ECS::ComponentTypeId type, ECS::ComponentEvent) {
            EXPECT_EQ(id, entity.id);
            changed.push_back(type);
        }), 0u);

    ASSERT_TRUE(world.SetPosition(door, {3, 0, 0}).Succeeded());
    ASSERT_TRUE(world.SetPosition(door, {3, 0, 0}).Succeeded());
    ASSERT_TRUE(world.SetVisible(door, false).Succeeded());
    ASSERT_TRUE(world.SetVisible(door, false).Succeeded());
    EXPECT_FALSE(world.SetPosition(door, {std::numeric_limits<float>::infinity(), 0, 0}).Succeeded());
    EXPECT_TRUE(state.ChangedSince(entity, ECS::TransformComponent::kTypeId, cursor));
    state.DispatchComponentEvents();
    EXPECT_EQ(changed, (std::vector<ECS::ComponentTypeId>{
        ECS::TransformComponent::kTypeId, ECS::EntityStateComponent::kTypeId}));
}

TEST(WorldStateScriptWorldTests, ComponentFiltersFollowNativeChangesAndHandleOrder)
{
    Simulation::WorldState state;
    WorldStateScriptWorld world(state);
    const auto first = world.AddEntity("first", "First");
    const auto second = world.AddEntity("second", "Second");
    constexpr int filter = ScriptTransform | ScriptTint;
    ASSERT_TRUE(world.HasComponents(first, filter));
    state.RemoveComponent<ECS::TintComponent>(*world.EcsEntity(first));
    EXPECT_FALSE(world.HasComponents(first, filter));
    auto matches = world.QueryComponents(filter);
    ASSERT_EQ(matches.size(), 1U);
    EXPECT_EQ(matches.front().value, second.value);

    ASSERT_TRUE(world.DestroyEntity(first).Succeeded());
    const auto replacement = world.AddEntity("first", "Replacement");
    EXPECT_FALSE(world.HasComponents(first, ScriptTransform));
    matches = world.QueryComponents(filter);
    ASSERT_EQ(matches.size(), 2U);
    EXPECT_EQ(matches[0].value, second.value);
    EXPECT_EQ(matches[1].value, replacement.value);
    EXPECT_TRUE(world.QueryComponents(0).empty());
    EXPECT_TRUE(world.QueryComponents(ScriptAllComponents + 1).empty());
}

TEST(WorldStateScriptWorldTests, CachedFilterPicksUpLateReplicaBindingsAndRecycledIds)
{
    Simulation::WorldState state;
    WorldStateScriptWorld world(state);
    const auto entity = state.CreateEntity();
    state.AddComponent<ECS::TransformComponent>(entity);
    EXPECT_TRUE(world.QueryComponents(ScriptTransform).empty());
    EXPECT_TRUE(world.QueryComponents(ScriptTransform).empty());
    const auto replica = world.BindReplica(entity, "door", "Door");
    ASSERT_TRUE(replica.IsValid());
    const auto check = [&](ScriptEntityHandle expected) {
        const auto matches = world.QueryComponents(ScriptTransform);
        ASSERT_EQ(matches.size(), 1u);
        EXPECT_EQ(matches[0].value, expected.value);
    };
    check(replica);
    check(replica);
    ASSERT_TRUE(state.DestroyEntity(entity));
    const auto next = world.AddEntity("crate", "Crate");
    ASSERT_EQ(world.EcsEntity(next)->id, entity.id);
    check(next);
    state.RemoveComponent<ECS::TransformComponent>(*world.EcsEntity(next));
    EXPECT_TRUE(world.QueryComponents(ScriptTransform).empty());
    EXPECT_EQ(world.QueryComponents(ScriptTint).size(), 1u);
    EXPECT_TRUE(world.QueryComponents(ScriptTransform).empty());
}

TEST(WorldStateScriptWorldTests, EffectiveFlagsCrossUnboundGroupsAndNeverReplaceLocalFlags)
{
    Simulation::WorldState state;
    WorldStateScriptWorld world(state);
    const auto root = world.AddEntity("root", "Root");
    const auto child = world.AddEntity("child", "Child");
    const auto group = state.CreateEntity();
    ASSERT_TRUE(state.SetParent(group, *world.EcsEntity(root)));
    ASSERT_TRUE(state.SetParent(*world.EcsEntity(child), group));
    ASSERT_TRUE(world.SetActive(root, false).Succeeded());
    EXPECT_TRUE(world.GetActive(child).value);
    EXPECT_TRUE(world.GetVisible(child).value);
    ASSERT_TRUE(world.GetActiveInHierarchy(child).Succeeded());
    EXPECT_FALSE(world.GetActiveInHierarchy(child).value);
    EXPECT_FALSE(world.GetVisibleInHierarchy(child).value);
    ASSERT_TRUE(world.SetActive(root, true).Succeeded());
    ASSERT_TRUE(world.SetVisible(root, false).Succeeded());
    EXPECT_TRUE(world.GetActiveInHierarchy(child).value);
    EXPECT_FALSE(world.GetVisibleInHierarchy(child).value);
    ASSERT_TRUE(world.ClearParent(child));
    EXPECT_TRUE(world.GetVisibleInHierarchy(child).value);
    ASSERT_TRUE(world.DestroyEntity(child).Succeeded());
    const auto replacement = world.AddEntity("child", "Child");
    EXPECT_TRUE(world.GetVisibleInHierarchy(replacement).value);
    EXPECT_FALSE(world.GetActiveInHierarchy(child).Succeeded());
    EXPECT_FALSE(world.GetVisibleInHierarchy(child).Succeeded());
}

TEST(WorldStateScriptWorldTests, ScopedQueriesOnlyExposeBoundLiveDescendants)
{
    Simulation::WorldState state;
    WorldStateScriptWorld world(state);
    const auto root = world.AddEntity("root", "Root");
    const auto door = world.AddEntity("door", "Door");
    const auto room = state.CreateEntity();
    ASSERT_TRUE(state.SetParent(room, *world.EcsEntity(root)));
    ASSERT_TRUE(state.SetParent(*world.EcsEntity(door), room));
    const auto rows = world.QueryInChildren(root, ScriptTransform, false);
    ASSERT_EQ(rows.size(), 1u);
    EXPECT_EQ(rows.front().value, door.value);
    EXPECT_EQ(world.QueryInChildren(root, 0, true).size(), 2u);
    ASSERT_TRUE(world.BindReplica(room, "room", "Room").IsValid());
    EXPECT_EQ(world.QueryInChildren(root, 0, true).size(), 3u);
    ASSERT_TRUE(world.SetActive(door, false).Succeeded());
    EXPECT_EQ(world.QueryInChildren(root, ScriptTransform, false).size(), 1u);
    EXPECT_TRUE(world.QueryInChildren(root, ScriptAllComponents + 1, true).empty());
    ASSERT_TRUE(world.DestroyEntity(root).Succeeded());
    EXPECT_TRUE(world.QueryInChildren(root, 0, true).empty());
}

TEST(WorldStateScriptWorldTests, ParentQueriesCrossUnboundNodesAndRefreshLateBindings)
{
    Simulation::WorldState state;
    WorldStateScriptWorld world(state);
    const auto ship = world.AddEntity("ship", "Ship");
    const auto deck = state.CreateEntity();
    const auto chair = world.AddEntity("chair", "Chair");
    const auto seat = world.AddEntity("seat", "Seat");
    ASSERT_TRUE(state.SetParent(deck, *world.EcsEntity(ship)));
    ASSERT_TRUE(state.SetParent(*world.EcsEntity(chair), deck));
    ASSERT_TRUE(world.SetParent(seat, chair));
    const auto first = world.QueryInParents(seat, 0, false);
    ASSERT_EQ(first.size(), 2u);
    EXPECT_EQ(first[0].value, chair.value);
    EXPECT_EQ(first[1].value, ship.value);
    const auto bound = world.BindReplica(deck, "deck", "Deck");
    ASSERT_TRUE(bound.IsValid());
    const auto rebound = world.QueryInParents(seat, 0, false);
    ASSERT_EQ(rebound.size(), 3u);
    EXPECT_EQ(rebound[1].value, bound.value);
    EXPECT_EQ(world.QueryInParents(seat, ScriptTransform, true).size(), 3u);
    EXPECT_TRUE(world.QueryInParents(seat, ScriptAllComponents + 1, true).empty());
    ASSERT_TRUE(world.SetParent(seat, ship));
    EXPECT_EQ(world.QueryInParents(seat, 0, false).size(), 1u);
    ASSERT_TRUE(world.DestroyEntity(ship).Succeeded());
    EXPECT_TRUE(world.QueryInParents(seat, 0, true).empty());
}

TEST(WorldStateScriptWorldTests, ParentAndDestructionFollowLiveEcsLinks)
{
    Simulation::WorldState state;
    WorldStateScriptWorld world(state);
    const auto child = world.AddEntity("seat", "Seat");
    const auto parent = world.AddEntity("car", "Car");
    ASSERT_TRUE(world.SetPosition(parent, {5, 0, 0}).Succeeded());
    ASSERT_TRUE(state.SetParent(*world.EcsEntity(child), *world.EcsEntity(parent)));
    EXPECT_EQ(world.Parent(child).value, parent.value);
    ASSERT_TRUE(world.ClearParent(child, ECS::ReparentMode::KeepWorld));
    EXPECT_FLOAT_EQ(world.GetPosition(child).position.x, 5);
    ASSERT_TRUE(world.SetParent(child, parent, ECS::ReparentMode::KeepWorld));
    EXPECT_FLOAT_EQ(world.GetPosition(child).position.x, 0);
    ASSERT_TRUE(state.ClearParent(*world.EcsEntity(child)));
    ASSERT_TRUE(world.DestroyEntity(parent).Succeeded());
    EXPECT_FALSE(world.IsDestroyed(child));
    EXPECT_FALSE(world.Parent(child).IsValid());
}

TEST(WorldStateScriptWorldTests, EntitiesAreWorldStateEntitiesWithStandardComponents)
{
    Simulation::WorldState state;
    WorldStateScriptWorld world(state);
    const auto first = world.AddEntity("crate", "Crate");
    const auto created = world.CreateEntity("Spark");
    ASSERT_TRUE(created.Succeeded());
    EXPECT_EQ(first.value, 1U);
    EXPECT_EQ(created.entity.value, 2U);
    EXPECT_EQ(world.HandleCount(), 2U);
    EXPECT_EQ(state.EntityCount(), 2U);
    EXPECT_EQ(world.StableId(created.entity), "runtime-entity-2");
    EXPECT_EQ(world.Name(created.entity), "Spark");
    EXPECT_EQ(world.Find("crate").value, first.value);
    EXPECT_TRUE(world.FindEntity("runtime-entity-2").Succeeded());
    EXPECT_FALSE(world.FindEntity("missing").Succeeded());

    const auto& registry = ECS::ComponentRegistry::Instance();
    EXPECT_EQ(registry.GetId<ECS::TransformComponent>(), ECS::TransformComponent::kTypeId);
    EXPECT_EQ(registry.GetId<ECS::EntityStateComponent>(), ECS::EntityStateComponent::kTypeId);
    EXPECT_EQ(registry.GetId<ECS::TintComponent>(), ECS::TintComponent::kTypeId);
    const auto ecs = world.EcsEntity(first);
    ASSERT_TRUE(ecs.has_value());
    EXPECT_NE(state.GetComponent<ECS::TransformComponent>(ecs->id), nullptr);
    EXPECT_NE(state.GetComponent<ECS::EntityStateComponent>(ecs->id), nullptr);
    EXPECT_NE(state.GetComponent<ECS::TintComponent>(ecs->id), nullptr);
}

TEST(WorldStateScriptWorldTests, ScriptCallsChangeComponentsInTheWorldState)
{
    Simulation::WorldState state;
    WorldStateScriptWorld world(state);
    const auto entity = world.AddEntity("door", "Door");
    const auto id = world.EcsEntity(entity)->id;

    ASSERT_TRUE(world.SetPosition(entity, {1.0F, 2.0F, 3.0F}).Succeeded());
    ASSERT_TRUE(world.SetRotation(entity, {0.0F, 1.0F, 0.0F, 0.0F}).Succeeded());
    ASSERT_TRUE(world.SetScale(entity, {2.0F, 2.0F, 2.0F}).Succeeded());
    ASSERT_TRUE(world.SetActive(entity, false).Succeeded());
    ASSERT_TRUE(world.SetVisible(entity, false).Succeeded());
    ASSERT_TRUE(world.SetColor(entity, {0.5F, 0.5F, 0.5F, 1.0F}).Succeeded());
    const auto* transform = state.GetComponent<ECS::TransformComponent>(id);
    EXPECT_FLOAT_EQ(transform->transform.position.z, 3.0F);
    EXPECT_FLOAT_EQ(transform->transform.rotation.y, 1.0F);
    EXPECT_FLOAT_EQ(transform->transform.scale.x, 2.0F);
    EXPECT_TRUE(transform->dirty.IsDirty(ECS::TransformComponent::kPosition));
    EXPECT_FALSE(state.GetComponent<ECS::EntityStateComponent>(id)->active);
    EXPECT_FALSE(state.GetComponent<ECS::EntityStateComponent>(id)->visible);
    EXPECT_FLOAT_EQ(state.GetComponent<ECS::TintComponent>(id)->rgba[0], 0.5F);
    EXPECT_FALSE(world.GetActive(entity).value);
    EXPECT_FLOAT_EQ(world.GetPosition(entity).position.y, 2.0F);

    const float nan = std::numeric_limits<float>::quiet_NaN();
    EXPECT_FALSE(world.SetPosition(entity, {nan, 0.0F, 0.0F}).Succeeded());
    EXPECT_FLOAT_EQ(world.GetPosition(entity).position.x, 1.0F);
    // An entity without a light refuses light calls.
    EXPECT_FALSE(world.GetLight(entity).Succeeded());
    EXPECT_FALSE(world.SetLight(entity, {}).Succeeded());
}

TEST(WorldStateScriptWorldTests, DestroyRemovesTheEntityAndInvalidatesItsHandle)
{
    Simulation::WorldState state;
    WorldStateScriptWorld world(state);
    const auto entity = world.AddEntity("door", "Door");
    ASSERT_TRUE(world.DestroyEntity(entity).Succeeded());
    EXPECT_EQ(state.EntityCount(), 0U);
    EXPECT_FALSE(world.Exists(entity));
    EXPECT_TRUE(world.IsDestroyed(entity));
    EXPECT_FALSE(world.EcsEntity(entity).has_value());
    const auto position = world.GetPosition(entity);
    EXPECT_FALSE(position.Succeeded());
    ASSERT_EQ(position.diagnostics.size(), 1U);
    EXPECT_EQ(position.diagnostics[0].diagnostic.code.value,
              ScriptHostDiagnostics::InvalidEntityHandle);

    // A reused WorldState id does not bring the old handle back.
    const auto next = world.AddEntity("crate", "Crate");
    EXPECT_FALSE(world.Exists(entity));
    EXPECT_TRUE(world.Exists(next));
    EXPECT_FALSE(world.Find("door").IsValid());
    EXPECT_FALSE(world.FindEntity("door").Succeeded());
    EXPECT_EQ(world.StableId(entity), "door");
}

TEST(WorldStateScriptWorldTests, DestroySubtreeSkipsChildIdReusedOutsideScripting)
{
    Simulation::WorldState state;
    WorldStateScriptWorld world(state);
    const auto root = world.AddEntity("root", "Root");
    const auto child = world.AddEntity("child", "Child");
    ASSERT_TRUE(world.SetParent(child, root));
    const auto old = world.EcsEntity(child);
    ASSERT_TRUE(old.has_value());
    state.DestroyEntity(old->id);
    const auto replacement = state.CreateEntity();
    ASSERT_EQ(replacement.id, old->id);
    ASSERT_FALSE(world.Exists(child));

    ASSERT_TRUE(world.DestroyEntity(root).Succeeded());
    EXPECT_TRUE(state.IsValid(replacement));
    EXPECT_EQ(state.EntityCount(), 1U);
}

TEST(WorldStateScriptWorldTests, StableLookupCanBeReusedWithoutRevivingAnOldHandle)
{
    Simulation::WorldState state;
    WorldStateScriptWorld world(state);
    const auto first = world.AddEntity("door", "Door");
    ASSERT_TRUE(world.DestroyEntity(first).Succeeded());
    const auto replacement = world.AddEntity("door", "New door");
    EXPECT_EQ(world.Find("door").value, replacement.value);
    EXPECT_NE(first.value, replacement.value);
    EXPECT_FALSE(world.Exists(first));
    EXPECT_FALSE(world.DestroyEntity(first).Succeeded());
    EXPECT_TRUE(world.Exists(replacement));
    EXPECT_EQ(world.Name(first), "Door");
}

TEST(WorldStateScriptWorldTests, GeneratedIdsDoNotShadowSceneObjects)
{
    Simulation::WorldState state;
    WorldStateScriptWorld world(state);
    const auto authored = world.AddEntity("runtime-entity-2", "Door");
    const auto created = world.CreateEntity("Light");
    ASSERT_TRUE(created.Succeeded());
    EXPECT_EQ(world.Find("runtime-entity-2").value, authored.value);
    EXPECT_NE(world.StableId(created.entity), "runtime-entity-2");
    EXPECT_EQ(world.Find(world.StableId(created.entity)).value, created.entity.value);
}

TEST(WorldStateScriptWorldTests, ReplacingWorldDoesNotRebindScriptObjects)
{
    Simulation::WorldState state;
    WorldStateScriptWorld world(state);
    const auto door = world.AddEntity("door", "Door");
    const auto original = world.EcsEntity(door);
    ASSERT_TRUE(original.has_value());
    state = Simulation::WorldState::Deserialize(state.Serialize());
    EXPECT_TRUE(state.IsAlive(original->id));
    EXPECT_FALSE(world.Exists(door));
    EXPECT_TRUE(world.IsDestroyed(door));
    EXPECT_FALSE(world.Find("door").IsValid());
    EXPECT_FALSE(world.DestroyEntity(door).Succeeded());
    EXPECT_EQ(state.EntityCount(), 1u);
}

TEST(WorldStateScriptWorldTests, DestroyTakesTheWholeSubtree)
{
    Simulation::WorldState state;
    WorldStateScriptWorld world(state);
    const auto root = world.AddEntity("root", "Root");
    const auto child = world.AddEntity("child", "Child");
    const auto grandchild = world.AddEntity("grandchild", "Grandchild");
    const auto other = world.AddEntity("other", "Other");
    ASSERT_TRUE(world.SetParent(child, root));
    ASSERT_TRUE(world.SetParent(grandchild, child));
    EXPECT_FALSE(world.SetParent(root, grandchild));  // would make a cycle
    EXPECT_FALSE(world.SetParent(other, other));

    ASSERT_TRUE(world.DestroyEntity(child).Succeeded());
    EXPECT_TRUE(world.Exists(root));
    EXPECT_FALSE(world.Exists(child));
    EXPECT_FALSE(world.Exists(grandchild));
    EXPECT_TRUE(world.Exists(other));
    EXPECT_EQ(state.EntityCount(), 2U);
    EXPECT_FALSE(world.SetParent(other, child));  // a destroyed parent is refused
}

TEST(WorldStateScriptWorldTests, PhysicsGoesThroughThePortOnlyForLiveEntities)
{
    Simulation::WorldState state;
    WorldStateScriptWorld world(state);
    const auto entity = world.AddEntity("crate", "Crate");
    const auto gone = world.AddEntity("gone", "Gone");
    ASSERT_TRUE(world.DestroyEntity(gone).Succeeded());
    EXPECT_FALSE(world.SetPhysicsVector(entity, ScriptPhysicsVector::Velocity, {1.0F, 0.0F, 0.0F})
                     .Succeeded());  // no port attached

    RecordingPhysics physics;
    world.AttachPhysics(&physics);
    ASSERT_TRUE(world.SetPhysicsVector(entity, ScriptPhysicsVector::Velocity, {1.0F, 0.0F, 0.0F})
                    .Succeeded());
    EXPECT_EQ(physics.last.value, entity.value);
    EXPECT_FLOAT_EQ(world.GetPhysicsVector(entity, ScriptPhysicsVector::Velocity).value.x, 1.0F);
    EXPECT_FALSE(world.ApplyForce(gone, ScriptForceMode::Impulse, {}).Succeeded());

    const auto ray = world.Raycast({}, {0.0F, -1.0F, 0.0F}, 10.0F, gone);
    ASSERT_TRUE(ray.Succeeded());
    EXPECT_TRUE(ray.hit);
    EXPECT_FALSE(physics.ignored.IsValid());  // a destroyed entity is not skipped
    EXPECT_FALSE(world.Raycast({}, {}, 10.0F, {}).Succeeded());  // zero direction
}

TEST(WorldStateScriptWorldTests, CloneKeepsScriptOrderAndRemapsNestedParentsAfterIdReuse)
{
    Simulation::WorldState state;
    WorldStateScriptWorld world(state);
    const auto root = world.AddEntity("root", "Root");
    const auto gone = world.AddEntity("gone", "Gone");
    const auto first = world.AddEntity("first", "First");
    ASSERT_TRUE(world.DestroyEntity(gone).Succeeded());
    const auto second = world.AddEntity("second", "Second");
    ASSERT_LT(world.EcsEntity(second)->id, world.EcsEntity(first)->id);
    const auto nested = world.AddEntity("nested", "Nested");
    ASSERT_TRUE(world.SetParent(first, root));
    ASSERT_TRUE(world.SetParent(second, root));
    ASSERT_TRUE(world.SetParent(nested, second));
    const auto copy = world.CloneEntity(root);
    ASSERT_TRUE(copy.Succeeded());
    const auto rows = world.QueryInChildren(copy.entity, 0, false);
    ASSERT_EQ(rows.size(), 3u);
    EXPECT_EQ(world.Name(rows[0]), "First");
    EXPECT_EQ(world.Name(rows[1]), "Second");
    EXPECT_EQ(world.Name(rows[2]), "Nested");
    EXPECT_EQ(world.Parent(rows[2]).value, rows[1].value);
    EXPECT_EQ(world.Parent(nested).value, second.value);
}

TEST(WorldStateScriptWorldTests, CloneBatchesReserveWholeTreesBeforeMakingAnyPart)
{
    Simulation::WorldState state;
    WorldStateScriptWorld world(state);
    const auto source = world.AddEntity("bee", "Bee");
    const auto child = world.AddEntity("lamp", "Lamp");
    ASSERT_TRUE(world.SetParent(child, source));
    ASSERT_TRUE(world.Set(child, ECS::LocalLightComponent{}));
    int width = -1;
    const auto images = world.CloneBatch(source, 2, true, width);
    ASSERT_TRUE(images.Succeeded());
    ASSERT_EQ(width, 2);
    EXPECT_EQ(world.HandleCount(), 6U);
    for (std::uint64_t i = 0; i < 2; ++i)
    {
        const ScriptEntityHandle top{images.entity.value + i * 2};
        const ScriptEntityHandle part{top.value + 1};
        EXPECT_TRUE(world.IsVisualCopy(top));
        EXPECT_TRUE(world.IsVisualCopy(part));
        EXPECT_EQ(world.Parent(part).value, top.value);
        EXPECT_EQ(world.Get<ECS::LocalLightComponent>(part), nullptr);
    }
    // 2 + 15 exceeds the per-step ceiling. No partial bodies or callbacks.
    EXPECT_FALSE(world.CloneBatch(source, 15, false, width).Succeeded());
    EXPECT_EQ(width, 0);
    EXPECT_EQ(world.HandleCount(), 6U);
    EXPECT_FALSE(world.CloneBatch(source, 0, false, width).Succeeded());
    world.BeginCloneStep();
    const auto bodies = world.CloneBatch(source, 16, false, width);
    ASSERT_TRUE(bodies.Succeeded());
    EXPECT_EQ(width, 2);
    EXPECT_FALSE(world.IsVisualCopy(bodies.entity));
    const ScriptEntityHandle lamp{bodies.entity.value + 1};
    EXPECT_NE(world.Get<ECS::LocalLightComponent>(lamp), nullptr);
    EXPECT_TRUE(world.CloneEntity(source).Succeeded());
}

TEST(WorldStateScriptWorldTests, CloneBudgetCountsEveryDescendantAndReclaimsDeadSubtrees)
{
    Simulation::WorldState state;
    WorldStateScriptWorld world(state);
    const auto source = world.AddEntity("tree", "Tree");
    for (int i = 0; i < 31; ++i)
        ASSERT_TRUE(world.SetParent(world.AddEntity("leaf" + std::to_string(i), "Leaf"), source));
    int width = 0;
    const auto batch = world.CloneBatch(source, 16, false, width);
    ASSERT_TRUE(batch.Succeeded());
    EXPECT_EQ(width, 32);
    world.BeginCloneStep();
    EXPECT_FALSE(world.CloneBatch(source, 1, true, width).Succeeded());
    EXPECT_EQ(world.HandleCount(), 544U);
    ASSERT_TRUE(world.DestroyEntity(batch.entity).Succeeded());
    EXPECT_TRUE(world.CloneBatch(source, 1, true, width).Succeeded());
    EXPECT_EQ(world.HandleCount(), 576U);
}

TEST(WorldStateScriptWorldTests, CloneCopiesTheEntityItsChildrenAndTheirState)
{
    Simulation::WorldState state;
    WorldStateScriptWorld world(state);
    const auto room = world.AddEntity("room", "Room");
    const auto coin = world.AddEntity("coin", "Coin");
    const auto shine = world.AddEntity("shine", "Shine");
    const auto gone = world.AddEntity("gone", "Gone");
    ASSERT_TRUE(world.SetParent(coin, room));
    ASSERT_TRUE(world.SetParent(shine, coin));
    ASSERT_TRUE(world.SetParent(gone, coin));
    ASSERT_TRUE(world.DestroyEntity(gone).Succeeded());
    ASSERT_TRUE(world.SetPosition(coin, {1.0F, 2.0F, 3.0F}).Succeeded());
    ASSERT_TRUE(world.SetVisible(coin, false).Succeeded());
    ASSERT_TRUE(world.SetColor(shine, {1.0F, 0.5F, 0.0F, 1.0F}).Succeeded());
    ASSERT_TRUE(world.Set(shine, ECS::LocalLightComponent{}));

    std::vector<std::pair<std::uint64_t, std::uint64_t>> cloned;
    world.SetEntityClonedListener([&](ScriptEntityHandle original, ScriptEntityHandle copy)
                                  { cloned.emplace_back(original.value, copy.value); });
    const auto copy = world.CloneEntity(coin);
    ASSERT_TRUE(copy.Succeeded());
    EXPECT_EQ(copy.entity.value, 5U);
    EXPECT_EQ(world.HandleCount(), 6U);
    EXPECT_EQ(world.StableId(copy.entity), "coin-copy-5");
    EXPECT_EQ(world.Name(copy.entity), "Coin");
    // Next to the original, and the destroyed child is not copied.
    EXPECT_EQ(world.Parent(copy.entity).value, room.value);
    const ScriptEntityHandle shineCopy{6};
    EXPECT_EQ(world.Parent(shineCopy).value, copy.entity.value);
    EXPECT_EQ(world.StableId(shineCopy), "shine-copy-6");
    EXPECT_FLOAT_EQ(world.GetPosition(copy.entity).position.z, 3.0F);
    EXPECT_FALSE(world.GetVisible(copy.entity).value);
    EXPECT_FLOAT_EQ(world.GetColor(shineCopy).color.g, 0.5F);
    EXPECT_NE(world.Get<ECS::LocalLightComponent>(shineCopy), nullptr);
    EXPECT_EQ(cloned, (std::vector<std::pair<std::uint64_t, std::uint64_t>>{{2, 5}, {3, 6}}));

    // Copies are independent, and a removed object cannot be copied.
    ASSERT_TRUE(world.SetPosition(copy.entity, {9.0F, 0.0F, 0.0F}).Succeeded());
    EXPECT_FLOAT_EQ(world.GetPosition(coin).position.x, 1.0F);
    EXPECT_FALSE(world.CloneEntity(gone).Succeeded());
    ASSERT_TRUE(world.DestroyEntity(copy.entity).Succeeded());
    EXPECT_TRUE(world.IsDestroyed(shineCopy));
    EXPECT_TRUE(world.Exists(shine));
}

TEST(WorldStateScriptWorldTests, TouchingListsOnlyOtherLiveEntities)
{
    Simulation::WorldState state;
    WorldStateScriptWorld world(state);
    const auto player = world.AddEntity("player", "Player");
    const auto coin = world.AddEntity("coin", "Coin");
    const auto gone = world.AddEntity("gone", "Gone");
    ASSERT_TRUE(world.DestroyEntity(gone).Succeeded());

    // Without physics nothing has a collider, so nothing touches.
    const auto none = world.Touching(player);
    ASSERT_TRUE(none.Succeeded());
    EXPECT_TRUE(none.entities.empty());

    RecordingPhysics physics;
    physics.touching = {coin, player, gone};
    world.AttachPhysics(&physics);
    const auto touching = world.Touching(player);
    ASSERT_TRUE(touching.Succeeded());
    EXPECT_EQ(physics.last.value, player.value);
    ASSERT_EQ(touching.entities.size(), 1U);
    EXPECT_EQ(touching.entities[0].value, coin.value);
    EXPECT_FALSE(world.Touching(gone).Succeeded());
}

TEST(WorldStateScriptWorldTests, MoveCharacterWalksThroughPhysicsAndTakesTheNewPosition)
{
    Simulation::WorldState state;
    WorldStateScriptWorld world(state);
    const auto player = world.AddEntity("player", "Player");
    const auto gone = world.AddEntity("gone", "Gone");
    ASSERT_TRUE(world.SetPosition(player, {1.0F, 2.0F, 3.0F}).Succeeded());
    ASSERT_TRUE(world.DestroyEntity(gone).Succeeded());

    // Without physics the move is free.
    const auto free = world.MoveCharacter(player, {1.0F, 0.0F, 0.0F});
    ASSERT_TRUE(free.Succeeded());
    EXPECT_FALSE(free.grounded);
    EXPECT_FLOAT_EQ(world.GetPosition(player).position.x, 2.0F);

    RecordingPhysics physics;
    world.AttachPhysics(&physics);
    const auto landed = world.MoveCharacter(player, {0.0F, -5.0F, 0.0F});
    ASSERT_TRUE(landed.Succeeded());
    EXPECT_EQ(physics.last.value, player.value);
    EXPECT_FLOAT_EQ(physics.from.y, 2.0F);
    EXPECT_TRUE(landed.grounded);
    EXPECT_FLOAT_EQ(landed.position.y, 0.0F);
    EXPECT_FLOAT_EQ(world.GetPosition(player).position.y, 0.0F);
    EXPECT_FALSE(world.MoveCharacter(gone, {1.0F, 0.0F, 0.0F}).Succeeded());
    EXPECT_FALSE(world.MoveCharacter(player, {NAN, 0.0F, 0.0F}).Succeeded());
}

TEST(WorldStateScriptWorldTests, LightsKeepTheirKindAndValidateValues)
{
    Simulation::WorldState state;
    WorldStateScriptWorld world(state);
    const auto sun = world.AddEntity("sun", "Sun");
    ASSERT_TRUE(world.Set(sun, ECS::DirectionalLightComponent{{1.0F, 1.0F, 1.0F}, 1.0F, true}));
    ScriptLight light;
    light.color = {0.2F, 0.4F, 0.6F, 1.0F};
    light.intensity = 3.0F;
    ASSERT_TRUE(world.SetLight(sun, light).Succeeded());
    const auto read = world.GetLight(sun);
    ASSERT_TRUE(read.Succeeded());
    EXPECT_FLOAT_EQ(read.light.color.b, 0.6F);
    EXPECT_FLOAT_EQ(read.light.intensity, 3.0F);
    EXPECT_TRUE(world.Get<ECS::DirectionalLightComponent>(sun)->castsShadows);
    light.intensity = -1.0F;
    EXPECT_FALSE(world.SetLight(sun, light).Succeeded());

    const auto bulb = world.AddEntity("bulb", "Bulb");
    ASSERT_TRUE(world.Set(bulb, ECS::LocalLightComponent{}));
    light.intensity = 1.0F;
    light.range = 0.0F;
    EXPECT_FALSE(world.SetLight(bulb, light).Succeeded());  // a point light needs a range
    light.range = 5.0F;
    ASSERT_TRUE(world.SetLight(bulb, light).Succeeded());
    EXPECT_FLOAT_EQ(world.GetLight(bulb).light.range, 5.0F);
}

} // namespace
} // namespace SagaEngine::Scripting
