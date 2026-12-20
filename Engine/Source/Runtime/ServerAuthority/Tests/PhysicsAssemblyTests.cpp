// SPDX-License-Identifier: MPL-2.0
#include "SagaEngine/ServerAuthority/Simulation/PhysicsAuthority.h"
#include "SagaEngine/ECS/Components/TransformComponent.h"

#if __has_include("SagaEngine/Replication/EcsSnapshotCodec.h")
#include "SagaEngine/Replication/ReplicationManager.h"
#include "SagaEngine/ServerAuthority/Simulation/PhysicsFireControl.h"
#include "SagaEngine/ServerAuthority/Simulation/PhysicsReplicaView.h"
#endif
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

TEST(PhysicsAssemblyLifetime, OldAssemblyCannotDestroyReboundPartsInTheSameWorld)
{
    RegisterPhysicsReplication();
    ECS::WorldState world;
    const auto anchor = world.CreateEntity();
    world.AddComponent<ECS::TransformComponent>(anchor);
    RigidBodyDesc support;
    support.type = BodyType::Static;
    const RigidBodyWorldConfig config{.capacity = 4, .gravity = 0, .tickRateHz = 64};
    PhysicsAssembly stale;
    {
        PhysicsAuthority first(world, config);
        const auto base = first.Attach(anchor, support).value();
        std::array<AssemblyPiece, 1> parts{};
        parts[0].shape = CollisionShape::Sphere(.25f);
        parts[0].position = {2, 0, 0};
        stale = first.SpawnAssembly(base, parts).value();
    }

    // Authority teardown detaches the bodies but preserves the ECS entities.
    ASSERT_EQ(stale.Parts().size(), 1u);
    const auto old = stale.Parts().front();
    ASSERT_TRUE(world.IsValid(old.entity));
    PhysicsAuthority next(world, config);
    const auto base = next.Attach(anchor, support).value();
    const auto live = next.Attach(old.entity, RigidBodyDesc{}).value();
    ASSERT_TRUE(next.Connect(base, live, FixedJoint{{1, 0, 0}}));
    std::vector<PhysicsBinding> roots{base, live};
    next.AssemblyRoots(stale, roots);
    ASSERT_EQ(roots.size(), 1u);
    EXPECT_EQ(roots.front(), PhysicsBinding{});
    next.DestroyAssembly(stale);
    EXPECT_TRUE(world.IsValid(live.entity));
    EXPECT_TRUE(next.Joint(live));
    EXPECT_EQ(next.Queries().BodyCount(), 2u);
}

TEST_F(PhysicsAssemblyTest, DisconnectMovedChildrenAndDetachTheRemainingParent)
{
    const auto anchor = Anchor();
    ASSERT_TRUE(sim.SetReplicated(anchor, true));
    auto pieces = Branch();
    pieces[1].parent.reset();
    const auto assembly = sim.SpawnAssembly(anchor, pieces, true).value();
    const auto part = assembly.Parts();
    // Removing the first child moves the last one into its slot.
    ASSERT_TRUE(sim.Disconnect(part[0]));
    ASSERT_TRUE(sim.Disconnect(part[2]));
    EXPECT_FALSE(sim.Disconnect(part[2]));
    ASSERT_TRUE(sim.Connect(anchor, part[0], pieces[0].weld));
    ASSERT_TRUE(sim.SetReplicated(anchor, false));
    for (auto body : part) EXPECT_FALSE(world.HasComponent<ReplicatedJoint>(body.entity));
    ASSERT_TRUE(sim.SetReplicated(anchor, true));
    for (auto body : part)
        EXPECT_EQ(world.HasComponent<ReplicatedJoint>(body.entity), body != part[2]);
    ASSERT_TRUE(sim.Detach(anchor));
    for (auto body : part) EXPECT_FALSE(world.HasComponent<ReplicatedJoint>(body.entity));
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

#if __has_include("SagaEngine/Replication/EcsSnapshotCodec.h")
using Client::Replication::ApplyOutcome;

struct PhysicsAssemblyReplicaTest : PhysicsAssemblyTest
{
    Replication::Interest::InterestManager interest;
    Replication::ReplicationManager manager;
    PhysicsReplicaView client;
    std::vector<std::uint8_t> frame;
    PhysicsBinding support{}, beam{}, tip{};

    void Start(bool publishBeam = true)
    {
        support = Anchor();
        ASSERT_TRUE(sim.SetReplicated(support, true));
        const auto parts = Branch();
        const auto assembly = sim.SpawnAssembly(support, parts, true).value();
        beam = assembly.Parts()[0];
        tip = assembly.Parts()[1];
        manager.Initialize(1);
        manager.SetWorldState(&world);
        manager.SetInterestManager(&interest);
        manager.SetReplicationFrequency(64);
        manager.RegisterEcsEntity(support.entity);
        if (publishBeam) manager.RegisterEcsEntity(beam.entity);
        manager.RegisterEcsEntity(tip.entity);
        manager.AddClient(1);
        interest.BindObserver(1, support.entity.id);
        ASSERT_TRUE(manager.BeginEcsReplication(1, support.entity));
        Send();
        ASSERT_EQ(client.Receive(frame), ApplyOutcome::Ok);
        ASSERT_TRUE(client.JointBreaks().empty());
    }

    void Send()
    {
        Step();
        manager.GatherZoneUpdates(1.f / 64, sim.LastTick());
        frame.clear();
        ASSERT_TRUE(manager.SendZoneUpdates(1, [&](const std::uint8_t* bytes, std::size_t n) {
            frame.assign(bytes, bytes + n);
            return true;
        }));
    }
};

TEST_F(PhysicsAssemblyReplicaTest, OneTransitionMovesIntactDescendantsToTheBrokenRoot)
{
    ASSERT_NO_FATAL_FAILURE(Start());
    const auto initial = frame;
    const auto root = client.FixedRoot(tip.entity.id);
    ASSERT_TRUE(root);
    EXPECT_TRUE(root->supported);
    EXPECT_EQ(root->generation, support.generation);
    ASSERT_TRUE(sim.Impulse(beam, {6, 0, 0}));
    ASSERT_NO_FATAL_FAILURE(Send());
    ASSERT_EQ(client.Receive(frame), ApplyOutcome::Ok);
    ASSERT_EQ(client.JointBreaks().size(), 1u);
    const auto event = client.JointBreaks().front();
    EXPECT_EQ(event.child.id, beam.entity.id);
    EXPECT_EQ(event.child.version, beam.entity.version);
    EXPECT_EQ(event.joint.childGeneration, beam.generation);
    EXPECT_EQ(event.joint.parentGeneration, support.generation);
    EXPECT_TRUE(event.joint.broken);
    EXPECT_EQ(event.observedTick, sim.LastTick());
    const auto released = client.FixedRoot(tip.entity.id);
    ASSERT_TRUE(released);
    EXPECT_FALSE(released->supported);
    EXPECT_EQ(released->entity.id, beam.entity.id);
    EXPECT_EQ(released->generation, beam.generation);
    EXPECT_EQ(client.Receive(frame), ApplyOutcome::DroppedDuplicate);
    EXPECT_TRUE(client.JointBreaks().empty());
    EXPECT_EQ(client.Receive(initial), ApplyOutcome::DroppedOld);
    EXPECT_TRUE(client.JointBreaks().empty());
    EXPECT_EQ(client.Receive({}), ApplyOutcome::InternalError);
    EXPECT_TRUE(client.JointBreaks().empty());

    // A new motion delta for the same broken link must not replay the event.
    ASSERT_TRUE(sim.Impulse(beam, {1, 0, 0}));
    ASSERT_NO_FATAL_FAILURE(Send());
    ASSERT_EQ(client.Receive(frame), ApplyOutcome::Ok);
    EXPECT_TRUE(client.JointBreaks().empty());
    ASSERT_TRUE(client.FixedRoot(tip.entity.id));
    EXPECT_FALSE(client.FixedRoot(tip.entity.id)->supported);
    EXPECT_EQ(client.FixedRoot(tip.entity.id)->generation, beam.generation);
}

TEST_F(PhysicsAssemblyReplicaTest, RewoundHitBreaksOneWeldAndMovesTheReplicaRoot)
{
    ASSERT_NO_FATAL_FAILURE(Start());
    ASSERT_TRUE(sim.ConfigureRayHistory(4, 8));
    // Shoot along the beam from the gap between support and first piece.
    const auto actor = world.CreateEntity();
    world.AddComponent<ECS::TransformComponent>(actor).transform.position = {.45f, 0, 0};
    RigidBodyDesc body;
    body.shape = CollisionShape::Sphere(.08f);
    const auto shooter = sim.Attach(actor, body, 7).value();
    PhysicsFireControl fire(sim, 7, shooter, {}, 6.f);
    ASSERT_NO_FATAL_FAILURE(Step());
    const auto seen = sim.LastTick();
    ASSERT_TRUE(fire.RecordAim({1, 0, 0}));
    auto command = Input::MakeInputCommand(1, static_cast<std::uint32_t>(seen), 0);
    Input::SetButton(command, Input::kButtonFire, true);
    ASSERT_NO_FATAL_FAILURE(Step());
    ASSERT_TRUE(fire.RecordAim({0, 1, 0}));
    const auto hit = fire.Submit(7, command, 1);
    ASSERT_TRUE(hit.Fired());
    ASSERT_EQ(hit.viewTick, seen);
    ASSERT_EQ(hit.ray.target, beam);
    ASSERT_TRUE(hit.impactPoint);
    EXPECT_EQ(fire.Submit(7, command, 1).decision, FireDecision::StaleSequence);
    ASSERT_TRUE(sim.Joint(beam));
    EXPECT_FALSE(sim.Joint(beam)->broken);

    ASSERT_NO_FATAL_FAILURE(Send());
    ASSERT_EQ(sim.JointBreaks().size(), 1u);
    EXPECT_EQ(sim.JointBreaks().front().child, beam);
    ASSERT_EQ(client.Receive(frame), ApplyOutcome::Ok);
    ASSERT_EQ(client.JointBreaks().size(), 1u);
    EXPECT_EQ(client.JointBreaks().front().child.id, beam.entity.id);
    const auto root = client.FixedRoot(tip.entity.id);
    ASSERT_TRUE(root);
    EXPECT_EQ(root->entity.id, beam.entity.id);
}

TEST_F(PhysicsAssemblyReplicaTest, LostBreakRepairsStateSilentlyForExistingAndNewViewers)
{
    ASSERT_NO_FATAL_FAILURE(Start());
    ASSERT_TRUE(sim.Sleep(beam));
    ASSERT_NO_FATAL_FAILURE(Send());
    ASSERT_EQ(client.Receive(frame), ApplyOutcome::Ok);
    ASSERT_TRUE(sim.Impulse(beam, {6, 0, 0}));
    ASSERT_NO_FATAL_FAILURE(Send());
    const auto lost = frame;
    const auto baseline = client.LastTick();
    ASSERT_TRUE(sim.Joint(beam)->broken);
    ASSERT_TRUE(sim.Impulse(beam, {1, 0, 0}));
    ASSERT_NO_FATAL_FAILURE(Send());
    EXPECT_EQ(client.Receive(frame), ApplyOutcome::MissingBaseline);
    EXPECT_EQ(client.LastTick(), baseline);
    const auto* stale = client.World().GetComponent<ReplicatedMotion>(beam.entity.id);
    ASSERT_NE(stale, nullptr);
    EXPECT_TRUE(stale->asleep);
    EXPECT_TRUE(client.JointBreaks().empty());
    ASSERT_TRUE(client.FixedRoot(tip.entity.id));
    ASSERT_TRUE(client.FixedRoot(tip.entity.id)->supported);
    ASSERT_TRUE(client.PollResync(sim.LastTick(), sim.LastTick()));
    ASSERT_TRUE(manager.BeginEcsReplication(1, support.entity));
    ASSERT_NO_FATAL_FAILURE(Send());
    PhysicsReplicaView newcomer;
    for (auto* viewer : {&client, &newcomer})
    {
        ASSERT_EQ(viewer->Receive(frame), ApplyOutcome::Ok);
        EXPECT_EQ(viewer->LastTick(), sim.LastTick());
        const auto* pose = viewer->World().GetComponent<ECS::TransformComponent>(beam.entity.id);
        ASSERT_NE(pose, nullptr);
        EXPECT_EQ(pose->transform.position, sim.State(beam)->position);
        const auto* motion = viewer->World().GetComponent<ReplicatedMotion>(beam.entity.id);
        ASSERT_NE(motion, nullptr);
        EXPECT_FALSE(motion->asleep);
        EXPECT_TRUE(viewer->JointBreaks().empty());
        const auto root = viewer->FixedRoot(tip.entity.id);
        ASSERT_TRUE(root);
        EXPECT_EQ(root->generation, beam.generation);
        EXPECT_FALSE(root->supported);
        EXPECT_EQ(viewer->Receive(lost), ApplyOutcome::DroppedOld);
        EXPECT_TRUE(viewer->JointBreaks().empty());
    }
}

TEST_F(PhysicsAssemblyReplicaTest, MissingParentDoesNotLookLikeAReleasedBranch)
{
    ASSERT_NO_FATAL_FAILURE(Start(false));
    ASSERT_TRUE(client.World().HasComponent<ReplicatedBody>(tip.entity.id));
    EXPECT_FALSE(client.FixedRoot(tip.entity.id));
    EXPECT_FALSE(client.FixedRoot(beam.entity.id));
    manager.RegisterEcsEntity(beam.entity);
    ASSERT_NO_FATAL_FAILURE(Send());
    ASSERT_EQ(client.Receive(frame), ApplyOutcome::Ok);
    ASSERT_TRUE(client.FixedRoot(tip.entity.id));
    EXPECT_EQ(client.FixedRoot(tip.entity.id)->generation, support.generation);
    EXPECT_TRUE(client.JointBreaks().empty());
}

TEST_F(PhysicsAssemblyReplicaTest, ReplacedBindingCannotInheritAPreviousBreakTransition)
{
    ASSERT_NO_FATAL_FAILURE(Start());
    ASSERT_TRUE(sim.Detach(beam));
    RigidBodyDesc d;
    d.shape = CollisionShape::Box(.3f, .25f, .25f);
    const auto next = sim.Attach(beam.entity, d).value();
    ASSERT_NE(next.generation, beam.generation);
    ASSERT_TRUE(sim.SetReplicated(next, true));
    ASSERT_TRUE(sim.Connect(support, next, FixedJoint{{.5f, 0, 0}, 5}));
    ASSERT_TRUE(sim.Impulse(next, {6, 0, 0}));
    ASSERT_NO_FATAL_FAILURE(Send());
    ASSERT_EQ(client.Receive(frame), ApplyOutcome::Ok);
    ASSERT_TRUE(client.Joint(next.entity.id));
    EXPECT_TRUE(client.Joint(next.entity.id)->broken);
    EXPECT_TRUE(client.JointBreaks().empty());
    ASSERT_TRUE(client.FixedRoot(next.entity.id));
    EXPECT_EQ(client.FixedRoot(next.entity.id)->generation, next.generation);
}
#endif
} // namespace
} // namespace SagaEngine::ServerAuthority::Simulation
