// SPDX-License-Identifier: MPL-2.0
#include "SagaEngine/ServerAuthority/Simulation/PhysicsAuthority.h"
#include "SagaEngine/ServerAuthority/Simulation/PhysicsReplicaView.h"
#include "SagaEngine/ECS/Components/TransformComponent.h"
#include "SagaEngine/ECS/ComponentSerializerRegistry.h"
#include <gtest/gtest.h>

#include <array>
#include <chrono>
#include <limits>
#include <thread>

#if __has_include("SagaEngine/Replication/EcsSnapshotCodec.h")
#include "SagaEngine/Replication/ReplicationManager.h"
#include <asio/ip/udp.hpp>
#endif

namespace SagaEngine::ServerAuthority::Simulation
{
namespace
{
using namespace SagaEngine::Physics;

TEST(PhysicsReplication, StableFieldCodecsRejectInvalidDataWithoutPartialWrites)
{
    RegisterPhysicsReplication();
    RegisterPhysicsReplication();
    const auto& registry = ECS::ComponentSerializerRegistry::Instance();
    const auto* body = registry.GetSerializer(ReplicatedBody::kTypeId);
    const auto* motion = registry.GetSerializer(ReplicatedMotion::kTypeId);
    ASSERT_NE(body, nullptr);
    ASSERT_NE(motion, nullptr);
    std::array<std::uint8_t, 44> bytes{};
    ReplicatedBody input{0x123456789ull, CollisionShape::Capsule(.25f, .5f),
                         {4, 2}, BodyType::Kinematic, true};
    input.shape.offset.y = .75f;
    ReplicatedBody output{};
    ASSERT_EQ(body->Serialize(&input, bytes.data(), bytes.size()), bytes.size());
    EXPECT_EQ(bytes[4], 0x89);
    EXPECT_EQ(bytes[8], 1);
    ASSERT_EQ(body->Deserialize(&output, bytes.data(), bytes.size()), bytes.size());
    EXPECT_EQ(output.generation, input.generation);
    EXPECT_EQ(output.shape.type, ShapeType::Capsule);
    EXPECT_EQ(output.shape.offset, input.shape.offset);
    EXPECT_EQ(output.filter.mask, 2u);
    EXPECT_TRUE(output.trigger);
    output.generation = 99;
    for (std::size_t i = 0; i < bytes.size(); ++i)
        EXPECT_EQ(body->Deserialize(&output, bytes.data(), i), 0u);
    for (auto index : {0, 1, 2, 3})
    {
        auto corrupt = bytes;
        corrupt[index] = 255;
        EXPECT_EQ(body->Deserialize(&output, corrupt.data(), corrupt.size()), 0u);
    }
    EXPECT_EQ(output.generation, 99u);
    input.shape.params.x = -1;
    EXPECT_EQ(body->Serialize(&input, bytes.data(), bytes.size()), 0u);

    ReplicatedMotion m{{1, 2, 3}, {-3, 1, 2}, 5, false}, copy;
    ASSERT_EQ(motion->Serialize(&m, bytes.data(), bytes.size()), 30u);
    ASSERT_EQ(motion->Deserialize(&copy, bytes.data(), 30), 30u);
    EXPECT_EQ(copy, m);
    bytes[8] = bytes[9] = 0xff;
    EXPECT_EQ(motion->Deserialize(&copy, bytes.data(), 30), 0u);
    EXPECT_EQ(copy, m);
    m.angular.x = std::numeric_limits<float>::infinity();
    EXPECT_EQ(motion->Serialize(&m, bytes.data(), 30), 0u);
}

TEST(PhysicsReplication, FixedJointCodecPreservesTheWireLayoutAndRejectsMotorData)
{
    RegisterPhysicsReplication();
    const auto* codec = ECS::ComponentSerializerRegistry::Instance().GetSerializer(ReplicatedJoint::kTypeId);
    ASSERT_NE(codec, nullptr);
    ReplicatedJoint image{12, 3, 4, 5, JointKind::Fixed, true};
    std::array<std::uint8_t, 46> bytes{};
    ASSERT_EQ(codec->Serialize(&image, bytes.data(), bytes.size()), bytes.size());
    EXPECT_EQ(bytes[1], 3u);
    ReplicatedJoint decoded{};
    ASSERT_EQ(codec->Deserialize(&decoded, bytes.data(), bytes.size()), bytes.size());
    EXPECT_EQ(decoded, image);
    bytes[3] = static_cast<std::uint8_t>(MotorMode::Velocity);
    EXPECT_EQ(codec->Deserialize(&decoded, bytes.data(), bytes.size()), 0u);
    EXPECT_EQ(decoded, image);
    image.maximum = 1;
    EXPECT_EQ(codec->Serialize(&image, bytes.data(), bytes.size()), 0u);
}

TEST(PhysicsReplication, FixedBreaksUseSessionTicksAndRetainStateUntilReconnected)
{
    RegisterPhysicsReplication();
    ECS::WorldState world;
    PhysicsAuthority sim(world, {.capacity = 8, .gravity = 0, .tickRateHz = 64}, 40);
    const auto spawn = [&](float x, BodyType type) {
        const auto entity = world.CreateEntity();
        world.AddComponent<ECS::TransformComponent>(entity).transform.position.x = x;
        RigidBodyDesc d;
        d.type = type;
        d.shape = CollisionShape::Sphere(.2f);
        const auto binding = sim.Attach(entity, d).value();
        EXPECT_TRUE(sim.SetReplicated(binding, true));
        return binding;
    };
    const auto root = spawn(0, BodyType::Static);
    const auto left = spawn(-1, BodyType::Dynamic);
    const auto right = spawn(1, BodyType::Dynamic);
    ASSERT_TRUE(sim.Connect(root, left, FixedJoint{{-1, 0, 0}, 20}));
    ASSERT_TRUE(sim.Connect(root, right, FixedJoint{{1, 0, 0}, 20}));
    ASSERT_TRUE(sim.Impulse(left, {-2, 0, 0}));
    ASSERT_TRUE(sim.Impulse(right, {2, 0, 0}));
    ASSERT_EQ(sim.Step(41, 1. / 64), PhysicsTickResult::Advanced);
    ASSERT_EQ(sim.JointBreaks().size(), 2u);
    EXPECT_NE(sim.JointBreaks()[0].child, sim.JointBreaks()[1].child);
    for (const auto& event : sim.JointBreaks())
    {
        EXPECT_EQ(event.tick, 41u);
        EXPECT_EQ(event.parent, root);
        EXPECT_TRUE(event.child == left || event.child == right);
        EXPECT_EQ(event.kind, JointKind::Fixed);
        EXPECT_GT(event.force, 20.f);
        ASSERT_TRUE(sim.Joint(event.child));
        EXPECT_TRUE(sim.Joint(event.child)->broken);
    }
    EXPECT_EQ(sim.Step(41, 1. / 64), PhysicsTickResult::Duplicate);
    EXPECT_EQ(sim.JointBreaks().size(), 2u);
    ASSERT_EQ(sim.Step(42, 1. / 64), PhysicsTickResult::Advanced);
    EXPECT_TRUE(sim.JointBreaks().empty());
    ASSERT_TRUE(world.HasComponent<ReplicatedJoint>(left.entity));
    EXPECT_TRUE(world.GetComponent<ReplicatedJoint>(left.entity)->broken);
    EXPECT_FALSE(sim.Connect(root, left, FixedJoint{}));
    ASSERT_TRUE(sim.Disconnect(left));
    ASSERT_TRUE(sim.Connect(root, left, FixedJoint{{-1, 0, 0}}));
    EXPECT_FALSE(sim.Joint(left)->broken);
    EXPECT_TRUE(sim.Joint(right)->broken);
}

TEST(PhysicsReplication, OptInAndDetachFollowTheBindingLifetime)
{
    RegisterPhysicsReplication();
    ECS::WorldState world;
    PhysicsAuthority sim(world, {.capacity = 8, .gravity = 0});
    const auto entity = world.CreateEntity();
    world.AddComponent<ECS::TransformComponent>(entity);
    auto first = sim.Attach(entity, {}).value();
    EXPECT_FALSE(world.HasComponent<ReplicatedBody>(entity));
    ASSERT_TRUE(sim.SetReplicated(first, true));
    ASSERT_TRUE(sim.SetReplicated(first, false));
    EXPECT_FALSE(world.HasComponent<ReplicatedMotion>(entity));
    EXPECT_TRUE(world.HasComponent<PhysicsMotion>(entity));
    ASSERT_TRUE(sim.SetReplicated(first, true));
    ASSERT_TRUE(sim.Detach(first));
    EXPECT_FALSE(world.HasComponent<ReplicatedBody>(entity));
    EXPECT_FALSE(world.HasComponent<ReplicatedMotion>(entity));
    auto second = sim.Attach(entity, {}).value();
    ASSERT_TRUE(sim.SetReplicated(second, true));
    ASSERT_NE(second.generation, first.generation);
    EXPECT_FALSE(sim.Teleport(first, {}, Math::Quat::Identity()));
    EXPECT_FALSE(sim.SetReplicated(first, false));
    ASSERT_TRUE(world.DestroyEntity(entity));
    EXPECT_EQ(sim.Step(1, 1. / 60), PhysicsTickResult::Advanced);
    EXPECT_FALSE(sim.State(second));
}

#if __has_include("SagaEngine/Replication/EcsSnapshotCodec.h")
using Client::Replication::ApplyOutcome;
using Udp = asio::ip::udp;
using Frame = std::vector<std::uint8_t>;
const Udp::endpoint loopback{asio::ip::address_v4::loopback(), 0};

TEST(PhysicsReplication, MissingBaselineRequiresFreshImageAndFailedEnqueueDoesNotAdvance)
{
    RegisterPhysicsReplication();
    ECS::WorldState world;
    PhysicsAuthority sim(world, {.capacity = 8, .gravity = 0, .tickRateHz = 64});
    Replication::Interest::InterestManager interest;
    Replication::ReplicationManager manager;
    manager.Initialize(1);
    manager.SetWorldState(&world);
    manager.SetInterestManager(&interest);
    const auto entity = world.CreateEntity();
    world.AddComponent<ECS::TransformComponent>(entity);
    auto body = sim.Attach(entity, {}).value();
    ASSERT_TRUE(sim.SetReplicated(body, true));
    manager.RegisterEcsEntity(entity);
    manager.AddClient(1);
    interest.BindObserver(1, entity.id);
    ASSERT_TRUE(manager.BeginEcsReplication(1, entity));
    PhysicsReplicaView client;
    Frame frame;
    const auto advance = [&] {
        const auto tick = sim.LastTick() + 1;
        ASSERT_EQ(sim.Step(tick, 1. / 64), PhysicsTickResult::Advanced);
        manager.GatherZoneUpdates(1.f / 64, tick);
    };
    const auto capture = [&](const std::uint8_t* data, std::size_t size) {
        frame.assign(data, data + size);
        return true;
    };
    ASSERT_TRUE(sim.Sleep(body));
    advance();
    EXPECT_FALSE(manager.SendZoneUpdates(1, [](const std::uint8_t*, std::size_t) { return false; }));
    ASSERT_TRUE(manager.SendZoneUpdates(1, capture));
    ASSERT_EQ(client.Receive(frame), ApplyOutcome::Ok);
    advance();
    EXPECT_FALSE(manager.SendZoneUpdates(1, capture)); // Nothing changed.
    ASSERT_TRUE(sim.Impulse(body, {1, 0, 0}));
    advance();
    ASSERT_TRUE(manager.SendZoneUpdates(1, capture)); // Lose this packet after enqueue.
    advance();
    ASSERT_TRUE(manager.SendZoneUpdates(1, capture));
    EXPECT_EQ(client.Receive(frame), ApplyOutcome::MissingBaseline);
    EXPECT_EQ(client.LastTick(), 1u);
    ASSERT_TRUE(client.World().HasComponent<ReplicatedMotion>(entity.id));
    EXPECT_TRUE(client.World().GetComponent<ReplicatedMotion>(entity.id)->asleep);
    ASSERT_TRUE(manager.BeginEcsReplication(1, entity));
    advance();
    ASSERT_TRUE(manager.SendZoneUpdates(1, capture));
    ASSERT_EQ(client.Receive(frame), ApplyOutcome::Ok);
    EXPECT_EQ(client.LastTick(), sim.LastTick());
    EXPECT_EQ(client.World().GetComponent<ECS::TransformComponent>(entity.id)->transform.position,
              sim.State(body)->position);
    EXPECT_FALSE(client.World().GetComponent<ReplicatedMotion>(entity.id)->asleep);
}

struct Peer
{
    explicit Peer(asio::io_context& io) : socket(io, loopback) { socket.non_blocking(true); }
    Udp::socket socket;
    PhysicsReplicaView view;
    Frame last;

    void Deliver(Replication::ReplicationManager& manager, ClientId client, Udp::socket& server)
    {
        const bool sent = manager.SendZoneUpdates(client, [&](const std::uint8_t* data, std::size_t n) {
            return server.send_to(asio::buffer(data, n), socket.local_endpoint()) == n;
        });
        if (!sent) return; // An unchanged view has no delta.
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(1);
        std::array<std::uint8_t, Networking::MAX_PACKET_SIZE> bytes;
        while (std::chrono::steady_clock::now() < deadline)
        {
            asio::error_code ec;
            Udp::endpoint sender;
            const auto n = socket.receive_from(asio::buffer(bytes), sender, 0, ec);
            if (ec == asio::error::would_block || ec == asio::error::try_again)
            {
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
                continue;
            }
            ASSERT_FALSE(ec) << ec.message();
            ASSERT_EQ(sender, server.local_endpoint());
            last.assign(bytes.begin(), bytes.begin() + n);
            ASSERT_EQ(view.Receive(last), ApplyOutcome::Ok);
            return;
        }
        FAIL() << "Local UDP delivery timed out";
    }
};

TEST(PhysicsReplication, JointCodecRejectsInvalidImagesWithoutMutation)
{
    RegisterPhysicsReplication();
    const auto* codec = ECS::ComponentSerializerRegistry::Instance().GetSerializer(ReplicatedJoint::kTypeId);
    ASSERT_NE(codec, nullptr);
    ReplicatedJoint input{12, 3, 4, 5, JointKind::Hinge, false, .25f, -1, 1,
                          {MotorMode::Position, .5f, 12}};
    std::array<std::uint8_t, 46> bytes{};
    ASSERT_EQ(codec->Serialize(&input, bytes.data(), bytes.size()), bytes.size());
    ReplicatedJoint out{};
    ASSERT_EQ(codec->Deserialize(&out, bytes.data(), bytes.size()), bytes.size());
    EXPECT_EQ(input, out);
    for (std::size_t n = 0; n < bytes.size(); ++n)
        EXPECT_EQ(codec->Deserialize(&out, bytes.data(), n), 0u);
    for (int i = 0; i < 4; ++i)
    {
        auto bad = bytes;
        bad[i] = 255;
        EXPECT_EQ(codec->Deserialize(&out, bad.data(), bad.size()), 0u);
    }
    EXPECT_EQ(input, out);
    input.value = std::numeric_limits<float>::quiet_NaN();
    EXPECT_EQ(codec->Serialize(&input, bytes.data(), bytes.size()), 0u);
}

TEST(PhysicsReplication, TwoPeersMatchChassisAndRagdollAcrossDriverTransfer)
{
    RegisterPhysicsReplication();
    ECS::WorldState world;
    PhysicsAuthority sim(world, {.capacity = 20, .tickRateHz = 64});
    Replication::Interest::InterestManager interest({.viewRadius = 100, .cullRadius = 120});
    Replication::ReplicationManager manager;
    manager.Initialize(2);
    manager.SetWorldState(&world);
    manager.SetInterestManager(&interest);
    manager.SetReplicationFrequency(64);
    const auto entity = [&](Math::Vec3 position) {
        auto e = world.CreateEntity();
        world.AddComponent<ECS::TransformComponent>(e).transform.position = position;
        return e;
    };
    RigidBodyDesc d;
    d.type = BodyType::Static;
    d.shape = CollisionShape::Box(50, .25f, 50);
    ASSERT_TRUE(sim.Attach(entity({0, -.25f, 0}), d));
    d.type = BodyType::Dynamic;
    d.mass = 1200;
    d.shape = CollisionShape::Box(.85f, .25f, 1.8f);
    const auto car = sim.AttachVehicle(entity({0, 1, 0}), d).value();
    const auto doll = sim.SpawnRagdoll({4, 1.5f, 0}).value();
    const auto pelvis = doll[DollPart::Pelvis];
    const auto chest = doll[DollPart::Chest];
    for (auto body : {car, pelvis, chest})
    {
        ASSERT_TRUE(sim.SetReplicated(body, true));
        manager.RegisterEcsEntity(body.entity);
    }
    asio::io_context io;
    Udp::socket server(io, loopback);
    Peer a(io), b(io);
    for (ClientId id : {1, 2})
    {
        manager.AddClient(id);
        interest.BindObserver(id, car.entity.id);
        ASSERT_TRUE(manager.BeginEcsReplication(id, car.entity));
    }
    ClientId driver = 1;
    auto epoch = sim.SetDriver(car, driver);
    for (std::uint64_t tick = 1; tick <= 144; ++tick)
    {
        if (tick == 85)
        {
            ASSERT_TRUE(sim.QueueDrive(1, car, {epoch, tick, tick, {.brake = 1}}));
            driver = 2;
            const auto old = epoch;
            epoch = sim.SetDriver(car, driver);
            ASSERT_FALSE(sim.QueueDrive(1, car, {old, tick, tick + 1, {.brake = 1}}));
            ASSERT_TRUE(sim.Impulse(chest, {28, 0, 0}));
        }
        ASSERT_TRUE(sim.QueueDrive(driver, car, {epoch, tick, tick, {.throttle = .75f}}));
        ASSERT_EQ(sim.Step(tick, 1. / 64), PhysicsTickResult::Advanced);
        manager.GatherZoneUpdates(1.f / 64, tick);
        a.Deliver(manager, 1, server);
        b.Deliver(manager, 2, server);
        for (const auto* peer : {&a, &b})
        {
            const auto& view = peer->view;
            for (auto body : {car, pelvis, chest})
            {
                auto* pose = view.World().GetComponent<ECS::TransformComponent>(body.entity.id);
                ASSERT_TRUE(pose);
                ASSERT_EQ(pose->transform.position, sim.State(body)->position) << tick;
            }
            ASSERT_EQ(view.Joint(chest.entity.id), sim.Joint(chest));
        }
    }
    EXPECT_GT(sim.State(car)->position.z, 1.f);
    EXPECT_EQ(sim.Joint(chest)->kind, JointKind::SwingTwist);
}

TEST(PhysicsReplication, TwoPeersObserveDoorChainBreakAndParentRemoval)
{
    RegisterPhysicsReplication();
    ECS::WorldState world;
    PhysicsAuthority sim(world, {.capacity = 8, .gravity = 0, .tickRateHz = 64});
    Replication::Interest::InterestManager interest({.viewRadius = 12, .cullRadius = 16});
    Replication::ReplicationManager manager;
    manager.Initialize(2);
    manager.SetWorldState(&world);
    manager.SetInterestManager(&interest);
    manager.SetReplicationFrequency(64);
    const auto spawn = [&](Math::Vec3 pos, BodyType type, CollisionShape shape) {
        const auto entity = world.CreateEntity();
        world.AddComponent<ECS::TransformComponent>(entity).transform.position = pos;
        manager.RegisterEcsEntity(entity);
        RigidBodyDesc d;
        d.type = type;
        d.shape = shape;
        const auto binding = sim.Attach(entity, d).value();
        EXPECT_TRUE(sim.SetReplicated(binding, true));
        return binding;
    };
    const auto peg = CollisionShape::Sphere(.12f);
    auto root = spawn({}, BodyType::Static, peg);
    auto door = spawn({2, 0, 0}, BodyType::Dynamic, CollisionShape::Box(.9f, 1, .1f));
    auto mid = spawn({0, -1, 0}, BodyType::Dynamic, peg);
    auto end = spawn({0, -2, 0}, BodyType::Dynamic, peg);
    auto plate = spawn({-2, 0, 0}, BodyType::Dynamic, peg);
    ASSERT_TRUE(sim.Connect(root, plate, FixedJoint{{-2, 0, 0}, 25}));
    ASSERT_TRUE(sim.Connect(root, door, HingeJoint{{1, 0, 0}, {0, 1, 0}, -1, 1}));
    ASSERT_TRUE(sim.Connect(root, mid, DistanceJoint{{}, {0, -1, 0}, 1, 1}));
    ASSERT_TRUE(sim.Connect(mid, end, DistanceJoint{{0, -1, 0}, {0, -2, 0}, 1, 1, 50}));
    EXPECT_FALSE(sim.Connect(root, end, DistanceJoint{}));
    asio::io_context io;
    Udp::socket server(io, loopback);
    Peer a(io), b(io);
    for (ClientId id : {1, 2})
    {
        manager.AddClient(id);
        interest.BindObserver(id, root.entity.id);
        ASSERT_TRUE(manager.BeginEcsReplication(id, root.entity));
    }
    auto step = [&] {
        const auto tick = sim.LastTick() + 1;
        ASSERT_EQ(sim.Step(tick, 1. / 64), PhysicsTickResult::Advanced);
        manager.GatherZoneUpdates(1.f / 64, tick);
        a.Deliver(manager, 1, server);
        b.Deliver(manager, 2, server);
    };
    step();
    ASSERT_TRUE(a.view.Joint(end.entity.id));
    ASSERT_TRUE(b.view.Joint(door.entity.id));
    ASSERT_TRUE(b.view.Joint(plate.entity.id));
    EXPECT_EQ(b.view.Joint(plate.entity.id)->kind, JointKind::Fixed);
    EXPECT_FALSE(b.view.Joint(plate.entity.id)->broken);
    const Frame initial = a.last;
    ASSERT_TRUE(sim.SetHingeMotor(door, {MotorMode::Velocity, 1, 10}));
    for (int i = 0; i < 12; ++i) step();
    ASSERT_GT(sim.Joint(door)->value, .05f);
    ASSERT_TRUE(sim.Impulse(end, {0, -8, 0}));
    ASSERT_TRUE(sim.Impulse(plate, {-2, 0, 0}));
    step();
    ASSERT_TRUE(sim.Joint(end)->broken);
    ASSERT_TRUE(sim.Joint(plate)->broken);
    EXPECT_EQ(sim.JointBreaks().size(), 2u);
    ASSERT_TRUE(manager.BeginEcsReplication(2, root.entity));
    step();
    for (auto binding : {door, mid, end, plate})
    {
        const auto image = sim.Joint(binding);
        ASSERT_TRUE(image);
        EXPECT_EQ(a.view.Joint(binding.entity.id), image);
        EXPECT_EQ(b.view.Joint(binding.entity.id), image);
    }
    EXPECT_EQ(a.view.Receive(initial), ApplyOutcome::DroppedOld);
    EXPECT_TRUE(a.view.Joint(end.entity.id)->broken);
    ASSERT_TRUE(sim.Detach(mid));
    step();
    EXPECT_FALSE(sim.Joint(end));
    EXPECT_FALSE(a.view.Joint(end.entity.id));
    EXPECT_FALSE(b.view.Joint(mid.entity.id));
    EXPECT_TRUE(b.view.Joint(door.entity.id));
    ASSERT_TRUE(sim.Disconnect(door));
    step();
    EXPECT_FALSE(a.view.Joint(door.entity.id));
    EXPECT_FALSE(b.view.Joint(door.entity.id));
}

TEST(PhysicsReplication, TwoLoopbackClientsObservePushSleepVisibilityAndDeletion)
{
    RegisterPhysicsReplication();
    ECS::WorldState world;
    PhysicsAuthority sim(world, {.capacity = 8, .gravity = 0, .tickRateHz = 64});
    Replication::Interest::InterestManager interest({.viewRadius = 12, .cullRadius = 16});
    Replication::ReplicationManager manager;
    manager.Initialize(2);
    manager.SetWorldState(&world);
    manager.SetInterestManager(&interest);
    manager.SetReplicationFrequency(64);
    const auto spawn = [&](float x) {
        auto entity = world.CreateEntity();
        world.AddComponent<ECS::TransformComponent>(entity).transform.position.x = x;
        manager.RegisterEcsEntity(entity);
        return entity;
    };
    auto actor = spawn(-1.25f), crate = spawn(0), observer = spawn(2);
    RigidBodyDesc d;
    d.fixedRotation = true;
    d.restitution = d.friction = d.linearDamping = 0;
    auto player = sim.Attach(actor, d, 1).value();
    d.shape = CollisionShape::Box(.5f, .5f, .5f);
    auto box = sim.Attach(crate, d).value();
    ASSERT_TRUE(sim.SetReplicated(player, true));
    ASSERT_TRUE(sim.SetReplicated(box, true));

    asio::io_context io;
    Udp::socket server(io, loopback);
    Peer a(io), b(io);
    manager.AddClient(1);
    interest.BindObserver(1, actor.id);
    ASSERT_TRUE(manager.BeginEcsReplication(1, actor));
    bool joined = false;
    auto step = [&] {
        const auto tick = sim.LastTick() + 1;
        ASSERT_EQ(sim.Step(tick, 1. / 64), PhysicsTickResult::Advanced);
        manager.GatherZoneUpdates(1.f / 64, tick);
        a.Deliver(manager, 1, server);
        if (joined) b.Deliver(manager, 2, server);
    };
    step();
    const Frame original = a.last;
    ASSERT_FALSE(original.empty());
    EXPECT_EQ(a.view.Receive(original), ApplyOutcome::DroppedDuplicate);
    for (unsigned i = 0; i < 16; ++i)
    {
        InputCommand cmd;
        cmd.sequence = cmd.clientTick = sim.LastTick() + 1;
        cmd.moveX = .65f;
        ASSERT_TRUE(sim.QueueMove(1, player, cmd));
        step();
    }
    const auto& left = a.view.World();
    const auto& right = b.view.World();
    EXPECT_FALSE(left.IsValid(crate)); // Server handles are world-local.
    ASSERT_EQ(left.Resolve(crate.id).version, crate.version);
    ASSERT_TRUE(left.HasComponent<ReplicatedBody>(crate.id));
    ASSERT_TRUE(left.HasComponent<ECS::TransformComponent>(crate.id));
    EXPECT_FALSE(left.HasComponent<PhysicsMotion>(crate.id));
    EXPECT_GT(sim.State(box)->position.x, .05f);
    EXPECT_EQ(left.GetComponent<ECS::TransformComponent>(crate.id)->transform.position, sim.State(box)->position);
    ASSERT_TRUE(sim.Teleport(box, {4, 0, 0}, Math::Quat::Identity()));
    ASSERT_TRUE(sim.Sleep(box));
    step();
    ASSERT_TRUE(sim.State(box)->asleep);
    manager.AddClient(2);
    interest.BindObserver(2, observer.id);
    ASSERT_TRUE(manager.BeginEcsReplication(2, observer));
    joined = true;
    step();
    ASSERT_TRUE(right.HasComponent<ReplicatedMotion>(crate.id));
    EXPECT_TRUE(right.GetComponent<ReplicatedMotion>(crate.id)->asleep);
    EXPECT_EQ(right.GetComponent<ReplicatedMotion>(crate.id)->teleportSerial, 1u);
    ASSERT_TRUE(sim.Impulse(box, {2, 0, 0}));
    step();
    EXPECT_FALSE(right.GetComponent<ReplicatedMotion>(crate.id)->asleep);
    EXPECT_GT(right.GetComponent<ReplicatedMotion>(crate.id)->linear.x, 0);
    auto moveObserver = [&](float x) {
        world.GetComponent<ECS::TransformComponent>(observer)->transform.position.x = x;
        world.MarkModified<ECS::TransformComponent>(observer);
        step();
    };
    moveObserver(80);
    ASSERT_FALSE(right.HasComponent<ReplicatedBody>(crate.id));
    EXPECT_FALSE(b.view.Sample(crate.id, static_cast<double>(sim.LastTick())));
    EXPECT_FALSE(left.IsValid(crate)); // Server handles are world-local.
    ASSERT_EQ(left.Resolve(crate.id).version, crate.version);
    ASSERT_TRUE(left.HasComponent<ReplicatedBody>(crate.id));
    ASSERT_TRUE(sim.SetShape(box, CollisionShape::Capsule(.3f, .4f)));
    EXPECT_FALSE(sim.SetShape(box, CollisionShape::Sphere(-1)));
    ASSERT_TRUE(sim.Teleport(box, {5, 1, 0}, Math::Quat::Identity()));
    step();
    ASSERT_FALSE(right.HasComponent<ReplicatedMotion>(crate.id));
    moveObserver(2);
    ASSERT_TRUE(right.HasComponent<ReplicatedBody>(crate.id));
    EXPECT_EQ(right.GetComponent<ReplicatedBody>(crate.id)->shape.type, ShapeType::Capsule);
    EXPECT_EQ(right.GetComponent<ReplicatedMotion>(crate.id)->teleportSerial, 2u);
    EXPECT_EQ(right.GetComponent<ECS::TransformComponent>(crate.id)->transform.position, sim.State(box)->position);
    const auto returned = b.view.Sample(crate.id, static_cast<double>(sim.LastTick()));
    ASSERT_TRUE(returned);
    EXPECT_EQ(returned->transform.position, sim.State(box)->position);
    EXPECT_FLOAT_EQ(returned->correction, 0);
    const Frame delayed = b.last;
    ASSERT_TRUE(sim.Detach(box));
    step();
    EXPECT_FALSE(right.HasComponent<ReplicatedMotion>(crate.id));
    EXPECT_FALSE(b.view.Sample(crate.id, static_cast<double>(sim.LastTick())));
    EXPECT_TRUE(right.HasComponent<ECS::TransformComponent>(crate.id));
    auto replacement = sim.Attach(crate, d).value();
    ASSERT_TRUE(sim.SetReplicated(replacement, true));
    step();
    ASSERT_TRUE(right.HasComponent<ReplicatedBody>(crate.id));
    EXPECT_EQ(right.GetComponent<ReplicatedBody>(crate.id)->generation, replacement.generation);
    ASSERT_TRUE(sim.Detach(replacement));
    manager.UnregisterEntity(crate.id);
    interest.RemoveEntity(crate.id);
    ASSERT_TRUE(world.DestroyEntity(crate));
    step();
    EXPECT_FALSE(left.IsAlive(crate.id));
    EXPECT_FALSE(right.IsAlive(crate.id));
    EXPECT_EQ(a.view.Receive(original), ApplyOutcome::DroppedOld);
    EXPECT_EQ(b.view.Receive(delayed), ApplyOutcome::DroppedOld);
    EXPECT_FALSE(left.IsAlive(crate.id));
    EXPECT_FALSE(right.IsAlive(crate.id));
    EXPECT_FALSE(a.view.Sample(crate.id, static_cast<double>(sim.LastTick())));
    EXPECT_FALSE(b.view.Sample(crate.id, static_cast<double>(sim.LastTick())));
    auto bad = original;
    bad.back() ^= 1;
    EXPECT_NE(a.view.Receive(bad), ApplyOutcome::Ok);
    EXPECT_FALSE(left.IsAlive(crate.id));
}
#endif
} // namespace
} // namespace SagaEngine::ServerAuthority::Simulation
