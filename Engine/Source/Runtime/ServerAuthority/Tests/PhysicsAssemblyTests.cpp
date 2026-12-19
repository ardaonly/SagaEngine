// SPDX-License-Identifier: MPL-2.0
#include "SagaEngine/ServerAuthority/Simulation/PhysicsAuthority.h"
#include "SagaEngine/ECS/Components/TransformComponent.h"

#include <gtest/gtest.h>
#include <array>
#include <limits>

namespace SagaEngine::ServerAuthority::Simulation
{
namespace
{
using namespace Physics;
using Math::Vec3;

struct PhysicsAssemblyTest : testing::Test
{
    static void SetUpTestSuite() { RegisterPhysicsReplication(); }
    ECS::WorldState world;
    PhysicsAuthority sim{world, {.capacity = 8, .gravity = 0, .tickRateHz = 64}};
    std::vector<PhysicsBinding> roots;
    PhysicsBinding Anchor(Vec3 p = {}, Math::Quat q = Math::Quat::Identity())
    {
        const auto entity = world.CreateEntity();
        auto& t = world.AddComponent<ECS::TransformComponent>(entity).transform;
        t.position = p;
        t.rotation = q;
        RigidBodyDesc d;
        d.type = BodyType::Static;
        d.shape = CollisionShape::Box(.2f, .2f, .2f);
        return sim.Attach(entity, d).value();
    }

    static std::array<AssemblyPiece, 3> Branch()
    {
        std::array<AssemblyPiece, 3> pieces{};
        pieces[0].position = {1, 0, 0};
        pieces[0].weld = {{.5f, 0, 0}, 5};
        pieces[1].position = {2, 0, 0};
        pieces[1].parent = 0;
        pieces[1].weld.pivot = {1.5f, 0, 0};
        pieces[2].position = {-1, 0, 0};
        pieces[2].weld.pivot = {-.5f, 0, 0};
        for (auto& piece : pieces) piece.shape = CollisionShape::Box(.3f, .25f, .25f);
        return pieces;
    }

    void Step()
    {
        ASSERT_EQ(sim.Step(sim.LastTick() + 1, 1. / 64), PhysicsTickResult::Advanced);
    }
};

TEST_F(PhysicsAssemblyTest, NestedPosesUseTheAnchorFrame)
{
    const Vec3 origin{7, 1, 3};
    const auto q = Math::Quat::FromAxisAngle({0, 1, 0}, .9f);
    const auto anchor = Anchor(origin, q);
    auto parts = Branch();
    parts[1].rotation = Math::Quat::FromAxisAngle({1, 0, 0}, .3f);
    const auto assembly = sim.SpawnAssembly(anchor, parts).value();
    ASSERT_EQ(assembly.Parts().size(), 3u);
    Step();
    const auto leaf = assembly.Parts()[1];
    const auto state = sim.State(leaf).value();
    EXPECT_LT((state.position - origin - q.Rotate(parts[1].position)).Length(), .001f);
    const auto up = Vec3::Up();
    EXPECT_LT((state.rotation.Rotate(up) - q.Rotate(parts[1].rotation.Rotate(up))).Length(), .001f);
    EXPECT_FALSE(world.HasComponent<ReplicatedBody>(leaf.entity));
    sim.AssemblyRoots(assembly, roots);
    ASSERT_EQ(roots.size(), 3u);
    for (auto root : roots) EXPECT_EQ(root, anchor);
}

TEST_F(PhysicsAssemblyTest, BrokenBranchFallsFreeWithIntactChildAndReplicatedLink)
{
    const auto anchor = Anchor();
    const auto parts = Branch();
    EXPECT_FALSE(sim.SpawnAssembly(anchor, parts, true));
    ASSERT_TRUE(sim.SetReplicated(anchor, true));
    const auto assembly = sim.SpawnAssembly(anchor, parts, true).value();
    const auto branch = assembly.Parts()[0];
    const auto leaf = assembly.Parts()[1];
    ASSERT_TRUE(sim.Impulse(branch, {6, 0, 0}));
    Step();
    ASSERT_EQ(sim.JointBreaks().size(), 1u);
    EXPECT_EQ(sim.JointBreaks().front().child, branch);
    sim.AssemblyRoots(assembly, roots);
    ASSERT_EQ(roots.size(), 3u);
    EXPECT_EQ(roots[0], branch);
    EXPECT_EQ(roots[1], branch);
    EXPECT_EQ(roots[2], anchor);
    const auto* broken = world.GetComponent<ReplicatedJoint>(branch.entity);
    const auto* intact = world.GetComponent<ReplicatedJoint>(leaf.entity);
    ASSERT_NE(broken, nullptr);
    ASSERT_NE(intact, nullptr);
    EXPECT_TRUE(broken->broken);
    EXPECT_FALSE(intact->broken);
    EXPECT_EQ(intact->parentGeneration, branch.generation);
    ASSERT_TRUE(sim.Impulse(branch, {2, 0, 0}));
    for (int i = 0; i < 12; ++i) Step();
    const auto a = sim.State(branch).value();
    const auto b = sim.State(leaf).value();
    EXPECT_GT(b.position.x, 2.05f);
    EXPECT_NEAR((b.position - a.position).Length(), 1.f, .01f);
    EXPECT_NEAR(sim.State(assembly.Parts()[2])->position.x, -1.f, .001f);
}

TEST_F(PhysicsAssemblyTest, ARealContactCanReleaseASupportedPiece)
{
    const auto anchor = Anchor();
    std::array<AssemblyPiece, 1> panel{};
    panel[0].position = {1, 0, 0};
    panel[0].shape = CollisionShape::Box(.55f, .1f, .4f);
    panel[0].weld = {{1, 0, 0}, 10};
    const auto assembly = sim.SpawnAssembly(anchor, panel).value();
    const auto slab = assembly.Parts()[0];
    Step();
    ASSERT_FALSE(sim.Joint(slab)->broken);

    RigidBodyDesc weight;
    weight.mass = 4.f;
    weight.shape = CollisionShape::Sphere(.2f);
    weight.velocity = {0, -8, 0};
    weight.continuous = true;
    const auto entity = world.CreateEntity();
    world.AddComponent<ECS::TransformComponent>(entity).transform.position = {1, 1.5f, 0};
    ASSERT_TRUE(sim.Attach(entity, weight));
    unsigned failures = 0;
    for (int i = 0; i < 32; ++i)
    {
        Step();
        for (const auto& event : sim.JointBreaks())
        {
            EXPECT_EQ(event.child, slab);
            EXPECT_GT(event.force, 10.f);
            ++failures;
        }
    }
    EXPECT_EQ(failures, 1u);
    EXPECT_TRUE(sim.Joint(slab)->broken);
    sim.AssemblyRoots(assembly, roots);
    ASSERT_EQ(roots.size(), 1u);
    EXPECT_EQ(roots.front(), slab);
}

TEST_F(PhysicsAssemblyTest, InvalidTopologyAndPartialSpawnsLeaveOnlyTheAnchor)
{
    const auto anchor = Anchor();
    auto parts = Branch();
    parts[1].parent = 2;
    EXPECT_FALSE(sim.SpawnAssembly(anchor, parts));
    parts[1].parent = 1;
    EXPECT_FALSE(sim.SpawnAssembly(anchor, parts));
    parts = Branch();
    parts[2].weld.breakTorque = std::numeric_limits<float>::infinity();
    EXPECT_FALSE(sim.SpawnAssembly(anchor, parts));
    parts = Branch();
    parts[2].shape = CollisionShape::Sphere(-1);
    EXPECT_FALSE(sim.SpawnAssembly(anchor, parts));
    EXPECT_EQ(world.EntityCount(), 1u);
    EXPECT_EQ(sim.Queries().BodyCount(), 1u);
    std::array<AssemblyPiece, 8> full{};
    for (std::size_t i = 0; i < full.size(); ++i)
        full[i].position.x = 2.f * float(i + 1);
    EXPECT_FALSE(sim.SpawnAssembly(anchor, full));
    Step();
    EXPECT_EQ(world.EntityCount(), 1u);
    EXPECT_EQ(sim.Queries().BodyCount(), 1u);
    EXPECT_TRUE(sim.State(anchor));
}

TEST_F(PhysicsAssemblyTest, TeardownPreservesReusedEntitiesAndTheHostAnchor)
{
    const auto anchor = Anchor();
    const auto parts = Branch();
    const auto assembly = sim.SpawnAssembly(anchor, parts).value();
    const auto old = assembly.Parts()[0];
    ASSERT_TRUE(sim.Detach(old));
    const auto replacement = sim.Attach(old.entity, RigidBodyDesc{}).value();
    ASSERT_NE(old.generation, replacement.generation);
    sim.AssemblyRoots(assembly, roots);
    ASSERT_EQ(roots.size(), 3u);
    EXPECT_EQ(roots[0], PhysicsBinding{});
    EXPECT_EQ(roots[1], assembly.Parts()[1]);
    EXPECT_EQ(roots[2], anchor);
    sim.DestroyAssembly(assembly);
    sim.DestroyAssembly(assembly);
    EXPECT_TRUE(sim.State(replacement));
    EXPECT_TRUE(sim.State(anchor));
    EXPECT_EQ(world.EntityCount(), 2u);
    EXPECT_EQ(sim.Queries().BodyCount(), 2u);
}

TEST_F(PhysicsAssemblyTest, RemovingTheAnchorReleasesEachBranchSeparately)
{
    const auto anchor = Anchor();
    const auto parts = Branch();
    const auto assembly = sim.SpawnAssembly(anchor, parts).value();
    ASSERT_TRUE(sim.Detach(anchor));
    sim.AssemblyRoots(assembly, roots);
    ASSERT_EQ(roots.size(), 3u);
    EXPECT_EQ(roots[0], assembly.Parts()[0]);
    EXPECT_EQ(roots[1], assembly.Parts()[0]);
    EXPECT_EQ(roots[2], assembly.Parts()[2]);
    sim.DestroyAssembly(assembly);
    EXPECT_TRUE(world.IsValid(anchor.entity));
    EXPECT_EQ(sim.Queries().BodyCount(), 0u);
}
} // namespace
} // namespace SagaEngine::ServerAuthority::Simulation
