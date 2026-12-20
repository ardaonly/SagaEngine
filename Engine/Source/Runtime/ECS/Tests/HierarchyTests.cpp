// SPDX-License-Identifier: MPL-2.0
/// @file HierarchyTests.cpp
/// @brief Tests for world hierarchy, transforms and persistence.

#include "SagaEngine/ECS/Components/EntityStateComponent.h"
#include "SagaEngine/ECS/Components/TransformComponent.h"
#include "SagaEngine/ECS/StandardComponents.h"
#include "SagaEngine/Core/Threading/JobSystem.h"
#include "SagaEngine/ECS/WorldState.h"

#include <gtest/gtest.h>
#include <algorithm>
#include <cstdint>
#include <stdexcept>

namespace SagaEngine::ECS {
namespace {

class HierarchyTests : public ::testing::Test
{
protected:
    void SetUp() override { EnsureStandardComponentsRegistered(); }
    WorldState world;
};

TEST_F(HierarchyTests, ProjectsLiveFlagsWithoutChangingLocalState)
{
    const auto root = world.CreateEntity();
    const auto group = world.CreateEntity();
    const auto leaf = world.CreateEntity();
    ASSERT_TRUE(world.SetParent(leaf, group));
    ASSERT_TRUE(world.SetParent(group, root));
    world.AddComponent<EntityStateComponent>(root, {false, true});
    world.AddComponent<EntityStateComponent>(leaf);
    const auto before = world.Serialize();
    const auto off = world.StateInHierarchy(leaf);
    EXPECT_FALSE(off.active);
    EXPECT_FALSE(off.visible);
    EXPECT_TRUE(world.GetComponent<EntityStateComponent>(leaf)->active);
    EXPECT_TRUE(world.GetComponent<EntityStateComponent>(leaf)->visible);
    EXPECT_EQ(world.Serialize(), before);

    auto restored = WorldState::Deserialize(before);
    const auto copy = restored.Resolve(leaf.id);
    EXPECT_FALSE(restored.StateInHierarchy(copy).active);
    ASSERT_TRUE(restored.ClearParent(copy));
    EXPECT_TRUE(restored.StateInHierarchy(copy).visible);

    *world.GetComponent<EntityStateComponent>(root) = {true, false};
    EXPECT_TRUE(world.StateInHierarchy(leaf).active);
    EXPECT_FALSE(world.StateInHierarchy(leaf).visible);
    world.GetComponent<EntityStateComponent>(leaf)->visible = false;
    world.RemoveComponent<EntityStateComponent>(root);
    EXPECT_TRUE(world.StateInHierarchy(group).visible);
    EXPECT_FALSE(world.StateInHierarchy(leaf).visible);
    ASSERT_TRUE(world.ClearParent(leaf));
    EXPECT_FALSE(world.StateInHierarchy(leaf).visible);
}

TEST_F(HierarchyTests, ProjectsOrderedFlagsAcrossMissingParentsAndRecycledSlots)
{
    const auto root = world.CreateEntity();
    const auto child = world.CreateEntity();
    const auto old = world.CreateEntity();
    ASSERT_TRUE(world.SetParent(child, root));
    world.AddComponent<EntityStateComponent>(root, {true, false});
    ASSERT_TRUE(world.DestroyEntity(old));
    const auto next = world.CreateEntity();
    ASSERT_EQ(next.id, old.id);
    WorldState other;
    const EntityHandle order[]{child, old, next, {}, other.CreateEntity(), child};
    const auto states = world.StatesInHierarchy(order);
    ASSERT_EQ(states.size(), 6u);
    for (std::size_t i = 0; i < states.size(); ++i)
    {
        const auto one = world.StateInHierarchy(order[i]);
        EXPECT_EQ(states[i].active, one.active);
        EXPECT_EQ(states[i].visible, one.visible);
    }
    EXPECT_TRUE(states[0].active);
    EXPECT_FALSE(states[0].visible);
    EXPECT_TRUE(states[2].visible);
    for (auto i : {1u, 3u, 4u})
    {
        EXPECT_FALSE(states[i].active);
        EXPECT_FALSE(states[i].visible);
    }
    ASSERT_TRUE(world.DestroyEntity(root));
    EXPECT_TRUE(world.StatesInHierarchy(order).front().visible);
}

TEST_F(HierarchyTests, ComposesLiveLocalTransformsThroughGroups)
{
    const auto child = world.CreateEntity();
    const auto group = world.CreateEntity();
    const auto root = world.CreateEntity();
    world.AddComponent<TransformComponent>(child).transform.position.x = 2;
    auto& basis = world.AddComponent<TransformComponent>(root).transform;
    basis.position.x = 10;
    basis.scale = {3, 2, 1};
    basis.rotation = Math::Quat::FromAxisAngle({0, 0, 1}, 1.57079633f);
    ASSERT_TRUE(world.SetParent(child, group));
    ASSERT_TRUE(world.SetParent(group, root));
    const auto initial = world.WorldTransforms();
    ASSERT_EQ(initial.size(), 3u);
    EXPECT_NEAR(initial.at(child.id).position.x, 10, 1e-5);
    EXPECT_NEAR(initial.at(child.id).position.y, 6, 1e-5);
    EXPECT_EQ(initial.at(child.id), *world.WorldTransform(child));
    basis.position.x = 30;
    EXPECT_NEAR(world.WorldTransform(child)->position.x, 30, 1e-5);
    EXPECT_NEAR(world.WorldTransforms().at(child.id).position.x, 30, 1e-5);
}

TEST_F(HierarchyTests, KeepWorldInvertsParentAndRejectsSingularBasisWithoutChanges)
{
    const auto child = world.CreateEntity();
    const auto parent = world.CreateEntity();
    const auto singular = world.CreateEntity();
    world.AddComponent<TransformComponent>(child).transform.position = {10, 4, 3};
    world.AddComponent<TransformComponent>(singular).transform.scale.z = 0;
    auto& basis = world.AddComponent<TransformComponent>(parent).transform;
    basis.position.x = 10;
    basis.scale = {2, 4, -3};
    basis.rotation = Math::Quat::FromAxisAngle({0, 0, 1}, 1.57079633f);
    ASSERT_TRUE(world.SetParent(child, parent, ReparentMode::KeepWorld));
    const auto& local = world.GetComponent<TransformComponent>(child)->transform;
    EXPECT_NEAR(local.position.x, 2, 1e-5);
    EXPECT_NEAR(local.position.z, -1, 1e-5);
    const auto basisPoint = world.WorldTransform(child)->TransformPoint({1,1,1});
    EXPECT_NEAR(basisPoint.x, 11, 1.e-5);
    EXPECT_NEAR(basisPoint.y, 5, 1.e-5);
    EXPECT_NEAR(basisPoint.z, 4, 1.e-5);
    const auto before = world.Serialize();
    EXPECT_FALSE(world.SetParent(child, singular, ReparentMode::KeepWorld));
    EXPECT_EQ(before, world.Serialize());
    ASSERT_TRUE(world.ClearParent(child, ReparentMode::KeepWorld));
    EXPECT_NEAR(local.position.x, 10, 1e-5);
    EXPECT_NEAR(local.position.y, 4, 1e-5);
    EXPECT_NEAR(local.position.z, 3, 1e-5);
    EXPECT_NEAR(local.rotation.w, 1, 1e-5);
    EXPECT_FLOAT_EQ(local.scale.x, 1.f);
    EXPECT_FLOAT_EQ(local.scale.y, 1.f);
    EXPECT_FLOAT_EQ(local.scale.z, 1.f);
    EXPECT_TRUE(world.Children(parent).empty());
}

TEST_F(HierarchyTests, ShearedChainPreservesWorldPointsAndRejectsLossyReparent)
{
    const auto root = world.CreateEntity();
    const auto joint = world.CreateEntity();
    const auto leaf = world.CreateEntity();
    world.AddComponent<TransformComponent>(root).transform.scale = {2,1,1};
    world.AddComponent<TransformComponent>(joint).transform.rotation =
        Math::Quat::FromAxisAngle({0,0,1}, .78539816f);
    world.AddComponent<TransformComponent>(leaf).transform.position = {1,0,0};
    ASSERT_TRUE(world.SetParent(joint, root));
    ASSERT_TRUE(world.SetParent(leaf, joint));
    const auto all = world.WorldTransforms();
    const auto point = all.at(leaf.id).position;
    EXPECT_NEAR(point.x, 1.41421356f, 1.e-5f);
    EXPECT_NEAR(point.y, .70710678f, 1.e-5f);
    EXPECT_EQ(*world.WorldTransform(leaf), all.at(leaf.id));
    const auto before = world.Serialize();
    EXPECT_FALSE(world.ClearParent(joint, ReparentMode::KeepWorld));
    EXPECT_FALSE(world.ClearParent(leaf, ReparentMode::KeepWorld));
    EXPECT_EQ(world.Parent(joint), root);
    EXPECT_EQ(before, world.Serialize());
}

TEST_F(HierarchyTests, KeepWorldRejectsShearedLocalBeforeChangingParents)
{
    const auto root = world.CreateEntity();
    const auto joint = world.CreateEntity();
    const auto leaf = world.CreateEntity();
    world.AddComponent<TransformComponent>(root).transform.scale = {2,1,1};
    world.AddComponent<TransformComponent>(joint).transform.rotation =
        Math::Quat::FromAxisAngle({0,0,1}, .78539816f);
    world.AddComponent<TransformComponent>(leaf).transform.position = {1,0,0};
    ASSERT_TRUE(world.SetParent(leaf, joint));
    const auto before = world.Serialize();
    EXPECT_FALSE(world.SetParent(leaf, root, ReparentMode::KeepWorld));
    EXPECT_EQ(world.Parent(leaf), joint);
    EXPECT_EQ(before, world.Serialize());
}

TEST_F(HierarchyTests, KeepWorldRefusesUnrepresentablePositionWithoutMovingTheChild)
{
    const auto child = world.CreateEntity();
    const auto parent = world.CreateEntity();
    world.AddComponent<TransformComponent>(child).transform.position = {1,2,3};
    world.AddComponent<TransformComponent>(parent).transform.position = {1.e8f,0,0};
    const auto before = world.Serialize();
    EXPECT_FALSE(world.SetParent(child, parent, ReparentMode::KeepWorld));
    EXPECT_EQ(world.Serialize(), before);
    EXPECT_TRUE(world.Children(parent).empty());
    EXPECT_EQ(world.WorldTransform(child)->position, Math::Vec3(1,2,3));
}

TEST_F(HierarchyTests, RejectsCyclesForeignHandlesAndStaleSlots)
{
    WorldState other;
    const auto root = world.CreateEntity();
    const auto branch = world.CreateEntity();
    const auto leaf = world.CreateEntity();
    ASSERT_TRUE(world.SetParent(branch, root));
    ASSERT_TRUE(world.SetParent(leaf, branch));
    EXPECT_FALSE(world.SetParent(root, leaf));
    EXPECT_FALSE(world.SetParent(root, root));
    EXPECT_FALSE(world.SetParent(leaf, other.CreateEntity()));
    ASSERT_TRUE(world.DestroyEntity(branch));
    const auto replacement = world.CreateEntity();
    ASSERT_EQ(branch.id, replacement.id);
    EXPECT_TRUE(world.Children(root).empty());
    EXPECT_FALSE(world.Parent(leaf).IsValid());
    EXPECT_FALSE(world.SetParent(leaf, branch));
    EXPECT_FALSE(world.WorldTransform(branch));
    EXPECT_FALSE(world.DestroySubtree(branch));
    EXPECT_TRUE(world.IsValid(replacement));
}

TEST_F(HierarchyTests, CopyAndTransactionalReparentKeepBothDirectionsConsistent)
{
    const auto a = world.CreateEntity();
    const auto b = world.CreateEntity();
    const auto c = world.CreateEntity();
    ASSERT_TRUE(world.SetParent(c, a));
    const auto copy = world;
    ASSERT_TRUE(world.TryUpdate([&](WorldState& draft) {
        return draft.SetParent(draft.Resolve(c.id), draft.Resolve(b.id));
    }));
    EXPECT_EQ(world.Parent(c), b);
    EXPECT_TRUE(world.Children(a).empty());
    EXPECT_EQ(world.Children(b), std::vector<EntityHandle>{c});
    EXPECT_EQ(copy.Parent(copy.Resolve(c.id)), copy.Resolve(a.id));
    EXPECT_FALSE(copy.Parent(c).IsValid());
    ASSERT_TRUE(world.DestroySubtree(b));
    EXPECT_TRUE(world.IsValid(a));
    EXPECT_FALSE(world.IsValid(c));
}

TEST_F(HierarchyTests, LinkOrderDoesNotAffectChildrenOrWorldHash)
{
    const auto root = world.CreateEntity();
    const auto a = world.CreateEntity();
    const auto b = world.CreateEntity();
    ASSERT_TRUE(world.SetParent(b, root));
    ASSERT_TRUE(world.SetParent(a, root));
    const auto hash = world.Hash();
    EXPECT_EQ(world.Children(root), (std::vector<EntityHandle>{a, b}));
    ASSERT_TRUE(world.ClearParent(b));
    EXPECT_NE(world.Hash(), hash);
    ASSERT_TRUE(world.SetParent(b, root));
    EXPECT_EQ(world.Hash(), hash);
}

TEST_F(HierarchyTests, SavesSortedLinksAndRejectsCorruptGraphs)
{
    const auto a = world.CreateEntity();
    const auto b = world.CreateEntity();
    const auto c = world.CreateEntity();
    const auto flat = world.Serialize();
    EXPECT_EQ(flat.at(4), 1);
    ASSERT_TRUE(world.SetParent(c, b));
    ASSERT_TRUE(world.SetParent(b, a));
    auto bytes = world.Serialize();
    EXPECT_EQ(bytes.at(4), 2);
    const auto restored = WorldState::Deserialize(bytes);
    EXPECT_EQ(restored.Serialize(), bytes);
    EXPECT_EQ(restored.Parent(restored.Resolve(c.id)), restored.Resolve(b.id));
    EXPECT_EQ(restored.Children(restored.Resolve(a.id)).size(), 1u);
    auto bad = bytes;
    bad.pop_back();
    EXPECT_THROW((void)WorldState::Deserialize(bad), std::runtime_error);
    bad = bytes;
    std::fill_n(bad.end() - 4, 4, std::uint8_t{0xff});
    EXPECT_THROW((void)WorldState::Deserialize(bad), std::runtime_error);
    bad = bytes;
    std::copy_n(bytes.end() - 16, 4, bad.end() - 8);
    EXPECT_THROW((void)WorldState::Deserialize(bad), std::runtime_error);
    // change b -> a to b -> c so b and c form a cycle
    std::copy_n(bytes.end() - 8, 4, bytes.end() - 12);
    EXPECT_THROW((void)WorldState::Deserialize(bytes), std::runtime_error);
    ASSERT_TRUE(world.ClearParent(c));
    ASSERT_TRUE(world.ClearParent(b));
    EXPECT_EQ(world.Serialize(), flat);
}

TEST_F(HierarchyTests, OrderedTransformsKeepScriptSlotsAndReadLiveParents)
{
    Core::JobSystem worker(1);
    const auto old = world.CreateEntity();
    ASSERT_TRUE(world.DestroyEntity(old));
    const auto leaf = world.CreateEntity();
    ASSERT_EQ(old.id, leaf.id);
    const auto group = world.CreateEntity();
    const auto root = world.CreateEntity();
    world.AddComponent<TransformComponent>(leaf).transform.position.x = 4;
    auto& basis = world.AddComponent<TransformComponent>(root).transform;
    basis.scale = {2, 3, 1};
    basis.rotation = Math::Quat::FromAxisAngle({0, 0, 1}, 0.5f);
    ASSERT_TRUE(world.SetParent(group, root));
    ASSERT_TRUE(world.SetParent(leaf, group));
    WorldState other;
    const auto foreign = other.CreateEntity();
    std::vector<EntityHandle> order{leaf, old, foreign, {}, group, leaf};
    const auto verify = [&] {
        const auto live = world.WorldTransforms();
        const auto serial = world.WorldTransforms(order);
        const auto parallel = world.WorldTransforms(order, &worker);
        ASSERT_EQ(parallel.size(), order.size());
        ASSERT_EQ(serial, parallel);
        for (std::size_t i = 0; i < order.size(); ++i)
            EXPECT_EQ(parallel[i], world.IsValid(order[i]) ? live.at(order[i].id) : Math::AffineTransform{});
    };
    verify();
    order.resize(WorldState::kParallelTransformThreshold + 1, leaf);
    order.back() = root;
    verify();
    basis.position = {2, 3, 7};
    verify();
    ASSERT_TRUE(world.ClearParent(group));
    verify();
    ASSERT_TRUE(world.DestroySubtree(group));
    verify();
}

TEST_F(HierarchyTests, TraversesAndDestroysDeepTreesWithoutRecursion)
{
    const auto root = world.CreateEntity();
    auto last = root;
    for (int i = 0; i < 4096; ++i)
    {
        const auto next = world.CreateEntity();
        ASSERT_TRUE(world.SetParent(next, last));
        last = next;
    }
    EXPECT_EQ(world.WorldTransforms().size(), 4097u);
    EXPECT_EQ(*world.WorldTransform(last), Math::Transform::Identity());
    world.AddComponent<TransformComponent>(root).transform.position.x = 42;
    const EntityHandle order[]{last, root};
    EXPECT_EQ(world.WorldTransforms(order)[0].position.x, 42);
    world.AddComponent<EntityStateComponent>(root, {false, true});
    EXPECT_FALSE(world.StateInHierarchy(last).active);
    EXPECT_FALSE(world.StatesInHierarchy(order)[0].visible);
    world.GetComponent<EntityStateComponent>(root)->active = true;
    EXPECT_TRUE(world.StatesInHierarchy(order)[0].visible);
    ASSERT_TRUE(world.DestroySubtree(root));
    EXPECT_EQ(world.EntityCount(), 0u);
}

} // namespace
} // namespace SagaEngine::ECS
