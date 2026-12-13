// SPDX-License-Identifier: MPL-2.0
#include "SagaEngine/ServerAuthority/Simulation/PhysicsPresentation.h"
#include <gtest/gtest.h>

#include <cmath>
#include <limits>
#include <stdexcept>

#if __has_include("SagaEngine/Replication/EcsSnapshotCodec.h")
#include "SagaEngine/ServerAuthority/Simulation/PhysicsAuthority.h"
#include "SagaEngine/ServerAuthority/Simulation/PhysicsReplicaView.h"
#include "SagaEngine/ECS/Components/TransformComponent.h"
#include "SagaEngine/Replication/ReplicationManager.h"
#include <asio/ip/udp.hpp>
#include <chrono>
#include <deque>
#include <thread>
#include <string>
#endif

namespace SagaEngine::ServerAuthority::Simulation
{
namespace
{
using namespace SagaEngine::Physics;

struct Timeline : testing::Test
{
    PhysicsPresentation view{{.tickRateHz = 10, .delayTicks = 2, .extrapolateTicks = 3,
                              .correctionTicks = 4, .snapDistance = 5}};
    ECS::EntityKey key{42, 7};
    ReplicatedBody body{1, CollisionShape::Box(1, 1, 1), {}, BodyType::Dynamic, false};
    ReplicatedMotion motion{{1, 0, 0}, {}, 0, false};

    bool Push(unsigned tick, float x, float yaw = 0)
    {
        Math::Transform pose;
        pose.position.x = x;
        pose.rotation = Math::Quat::FromAxisAngle({0, 1, 0}, yaw);
        return view.Push(key, tick, pose, body, motion);
    }

    PresentedPose At(double time) { return view.Sample(key.id, time).value(); }
};

TEST_F(Timeline, FractionalInterpolationAndShortestRotationAcrossRingWrap)
{
    for (unsigned i = 1; i <= 50; ++i)
        ASSERT_TRUE(Push(i, static_cast<float>(i), i == 50 ? -3.f : 3.f));
    EXPECT_FALSE(Push(49, 4));
    EXPECT_FALSE(Push(50, 4));
    EXPECT_FLOAT_EQ(At(2).transform.position.x, 19.f);
    const auto p = At(51.5);
    EXPECT_EQ(p.mode, PoseMode::Interpolated);
    EXPECT_FLOAT_EQ(p.transform.position.x, 49.5f);
    EXPECT_NEAR(std::abs(p.transform.rotation.y), 1.f, .001f);
    EXPECT_EQ(At(40).transform, p.transform); // Synchronization cannot rewind playback.
}

TEST_F(Timeline, StopsLinearAndAngularPredictionAtTheBudget)
{
    motion.angular.y = 2;
    ASSERT_TRUE(Push(10, 0));
    auto p = At(13);
    EXPECT_EQ(p.mode, PoseMode::Extrapolated);
    EXPECT_NEAR(p.transform.position.x, .1f, 1e-5f);
    EXPECT_NEAR(p.transform.rotation.y, std::sin(.1f), 1e-5f);
    const auto capped = At(20);
    EXPECT_EQ(capped.mode, PoseMode::Capped);
    EXPECT_NEAR(capped.transform.position.x, .3f, 1e-5f);
    EXPECT_NEAR(capped.transform.rotation.y, std::sin(.3f), 1e-5f);
    EXPECT_EQ(At(200).transform, capped.transform);
}

TEST_F(Timeline, ReconcilesTheDisplayedPoseOverAFixedWindow)
{
    motion.angular.y = 1;
    ASSERT_TRUE(Push(10, 0));
    const auto shown = At(15);
    motion.asleep = true;
    ASSERT_TRUE(Push(13, 1));
    EXPECT_NEAR(At(15).transform.position.x, shown.transform.position.x, 1e-5f);
    EXPECT_NEAR(At(15).transform.rotation.y, shown.transform.rotation.y, 1e-5f);
    EXPECT_NEAR(At(17).correction, .35f, 1e-5f);
    EXPECT_NEAR(At(17).transform.position.x, .65f, 1e-5f);
    EXPECT_FLOAT_EQ(At(19).correction, 0);
    EXPECT_FLOAT_EQ(At(19).transform.position.x, 1);
    EXPECT_NEAR(At(19).transform.rotation.y, 0, 1e-5f);
}

TEST_F(Timeline, NeverBlendsAcrossTeleportRebindReuseOrVisibility)
{
    ASSERT_TRUE(Push(1, 0));
    At(5);
    ++motion.teleportSerial;
    ASSERT_TRUE(Push(4, 1));
    EXPECT_FLOAT_EQ(At(5).transform.position.x, 1);
    ++body.generation;
    ASSERT_TRUE(Push(5, 2));
    EXPECT_FLOAT_EQ(At(6).transform.position.x, 2);
    ++key.version;
    ASSERT_TRUE(Push(6, 3));
    EXPECT_FLOAT_EQ(At(7).transform.position.x, 3);
    ASSERT_TRUE(Push(7, 40));
    EXPECT_FLOAT_EQ(At(8).transform.position.x, 40);
    view.Remove(key.id);
    EXPECT_FALSE(view.Sample(key.id, 9));
    ASSERT_TRUE(Push(20, 2));
    EXPECT_FLOAT_EQ(At(20).transform.position.x, 2);
}

TEST_F(Timeline, SleepAndStaticHoldAndWakeDoesNotSpreadAcrossIdleTime)
{
    motion.asleep = true;
    ASSERT_TRUE(Push(1, 0));
    EXPECT_FLOAT_EQ(At(20).transform.position.x, 0);
    motion.asleep = false;
    ASSERT_TRUE(Push(100, 1));
    EXPECT_FLOAT_EQ(At(100).transform.position.x, 0);
    EXPECT_FLOAT_EQ(At(101.5).transform.position.x, .5f);
    body.type = BodyType::Static;
    ASSERT_TRUE(Push(102, 2));
    EXPECT_FLOAT_EQ(At(300).transform.position.x, 2);
}

TEST_F(Timeline, SparseWakePreservesTheLastMovingSegment)
{
    ASSERT_TRUE(Push(1, 0));
    motion.linear = {};
    ASSERT_TRUE(Push(2, 1));
    motion.linear.x = 1;
    ASSERT_TRUE(Push(60, 2));
    EXPECT_FLOAT_EQ(At(3.5).transform.position.x, .5f);
    EXPECT_FLOAT_EQ(At(4).transform.position.x, 1);
    EXPECT_FLOAT_EQ(At(61).transform.position.x, 1);
    EXPECT_FLOAT_EQ(At(61.5).transform.position.x, 1.5f);
}

TEST_F(Timeline, RejectsInvalidConfigurationAndNonFiniteInputs)
{
    EXPECT_THROW((PhysicsPresentation(PresentationConfig{.tickRateHz = 0})), std::invalid_argument);
    EXPECT_THROW((PhysicsPresentation(PresentationConfig{.delayTicks = 32})), std::invalid_argument);
    EXPECT_FALSE(Push(0, 1));
    EXPECT_FALSE(Push(1, std::numeric_limits<float>::infinity()));
    EXPECT_EQ(view.Size(), 0u);
    ASSERT_TRUE(Push(1, 3));
    EXPECT_FALSE(view.Sample(key.id, std::numeric_limits<double>::quiet_NaN()));
    EXPECT_FLOAT_EQ(At(1).transform.position.x, 3);
}

#if __has_include("SagaEngine/Replication/EcsSnapshotCodec.h")
using Udp = asio::ip::udp;
using Frame = std::vector<std::uint8_t>;
using Client::Replication::ApplyOutcome;
const Udp::endpoint localAddress{asio::ip::address_v4::loopback(), 0};

// The test controls delivery ticks, not wall-clock physics. Transfer the
// actual packet between distinct endpoints with a bounded receive wait.
Frame Transfer(Udp::socket& from, Udp::socket& to, const Frame& bytes)
{
    if (from.send_to(asio::buffer(bytes), to.local_endpoint()) != bytes.size())
        throw std::runtime_error("Incomplete UDP send");
    const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(1);
    Frame result(Networking::MAX_PACKET_SIZE);
    while (std::chrono::steady_clock::now() < until)
    {
        Udp::endpoint sender;
        asio::error_code ec;
        const auto n = to.receive_from(asio::buffer(result), sender, 0, ec);
        if (ec == asio::error::would_block || ec == asio::error::try_again)
        {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
            continue;
        }
        if (ec || sender != from.local_endpoint()) throw std::runtime_error("Unexpected sender");
        result.resize(n);
        return result;
    }
    throw std::runtime_error("UDP timeout");
}

struct Link
{
    Link(asio::io_context& io, ClientId id, unsigned delay)
        : socket(io, localAddress), client(id), latency(delay) { socket.non_blocking(true); }
    Udp::socket socket;
    ClientId client;
    unsigned latency;
    PhysicsReplicaView replica;
    std::deque<std::pair<unsigned, Frame>> pending;
    std::uint64_t sent{}, advertised{};
    unsigned drops{}, requests{}, recovered{}, converged{}, extrapolated{};
    float maxError{};
};

TEST(PhysicsNetwork, TwoDelayedUdpViewsRecoverLostDeltasAndConvergeOnCrateAndDoor)
{
    RegisterPhysicsReplication();
    ECS::WorldState world;
    PhysicsAuthority sim(world, {.capacity = 8, .gravity = 0, .tickRateHz = 64});
    Replication::Interest::InterestManager interest;
    Replication::ReplicationManager manager;
    manager.Initialize(2);
    manager.SetWorldState(&world);
    manager.SetInterestManager(&interest);
    manager.SetReplicationFrequency(64);
    const auto spawn = [&](float x, BodyType type) {
        auto e = world.CreateEntity();
        world.AddComponent<ECS::TransformComponent>(e).transform.position.x = x;
        RigidBodyDesc desc;
        desc.type = type;
        desc.shape = CollisionShape::Box(.4f, .4f, .4f);
        desc.linearDamping = 0;
        auto binding = sim.Attach(e, desc).value();
        if (!sim.SetReplicated(binding, true)) throw std::logic_error("Publication failed");
        manager.RegisterEcsEntity(e);
        return binding;
    };
    const auto box = spawn(0, BodyType::Dynamic);
    const auto door = spawn(6, BodyType::Kinematic);
    asio::io_context io;
    Udp::socket server(io, localAddress);
    server.non_blocking(true);
    Link a(io, 1, 2), b(io, 2, 5);
    for (auto* peer : {&a, &b})
    {
        manager.AddClient(peer->client);
        interest.BindObserver(peer->client, door.entity.id);
        ASSERT_TRUE(manager.BeginEcsReplication(peer->client, door.entity));
    }
    ASSERT_TRUE(sim.Impulse(box, {2, 0, 0}));
    constexpr unsigned stop = 96;
    for (unsigned t = 1; t <= 192; ++t)
    {
        if (t == stop) ASSERT_TRUE(sim.Sleep(box));
        if (t >= 24 && t < stop)
            ASSERT_TRUE(sim.SetTarget(door, {6, float(t - 23) / 32.f, 0}, Math::Quat::Identity()));
        ASSERT_EQ(sim.Step(t, 1. / 64), PhysicsTickResult::Advanced);
        manager.GatherZoneUpdates(1.f / 64, t);
        for (auto* peer : {&a, &b})
        {
            auto& p = *peer;
            manager.SendZoneUpdates(p.client, [&](const std::uint8_t* data, std::size_t size) {
                p.sent = t;
                // A loses the very last state change. B loses its first
                // repair request as well as a burst of data packets.
                if ((p.client == 1 && (t == 20 || (t >= stop && t < stop + 5))) ||
                    (p.client == 2 && t >= 30 && t <= 38))
                    ++p.drops;
                else p.pending.emplace_back(t + p.latency, Frame(data, data + size));
                return true;
            });
            while (!p.pending.empty() && p.pending.front().first <= t)
            {
                const auto data = Transfer(server, p.socket, p.pending.front().second);
                p.pending.pop_front();
                const auto outcome = p.replica.Receive(data);
                ASSERT_TRUE(outcome == ApplyOutcome::Ok || outcome == ApplyOutcome::MissingBaseline);
                if (outcome == ApplyOutcome::Ok && p.requests && !p.recovered)
                    p.recovered = t;
            }
            // Control messages here are test-local. A production host can
            // piggyback the last enqueued tick on its existing heartbeat.
            if (t % 8 == 0)
            {
                Networking::Packet heartbeat(Networking::PacketType::KeepAlive);
                ASSERT_TRUE(heartbeat.Write(p.sent));
                const auto data = Transfer(server, p.socket, heartbeat.GetSerializedData());
                Networking::Packet packet;
                ASSERT_TRUE(Networking::Packet::Deserialize(data.data(), data.size(), packet));
                std::size_t offset = 0;
                ASSERT_TRUE(packet.Read(p.advertised, offset));
            }
            if (p.replica.PollResync(t, p.advertised))
            {
                ++p.requests;
                if (p.client != 2 || p.requests != 1)
                {
                    Networking::Packet request(Networking::PacketType::Nack);
                    ASSERT_TRUE(request.Write(p.replica.LastTick()));
                    const auto data = Transfer(p.socket, server, request.GetSerializedData());
                    Networking::Packet packet;
                    ASSERT_TRUE(Networking::Packet::Deserialize(data.data(), data.size(), packet));
                    ASSERT_EQ(packet.GetType(), Networking::PacketType::Nack);
                    ASSERT_TRUE(manager.BeginEcsReplication(p.client, door.entity));
                }
            }
            const auto pose = p.replica.Sample(box.entity.id, t);
            const auto gate = p.replica.Sample(door.entity.id, t);
            if (!pose || !gate) continue;
            if (pose->mode == PoseMode::Extrapolated) ++p.extrapolated;
            const float error = std::max(
                pose->transform.position.DistanceTo(sim.State(box)->position),
                gate->transform.position.DistanceTo(sim.State(door)->position));
            p.maxError = std::max(p.maxError, error);
            if (t >= stop && error < .0001f && p.replica.LastTick() >= stop && !p.converged)
                p.converged = t;
        }
    }
    for (auto* peer : {&a, &b})
    {
        auto& p = *peer;
        EXPECT_GE(p.drops, 2u);
        EXPECT_EQ(p.requests, 2u);
        EXPECT_GT(p.recovered, 0u);
        EXPECT_GT(p.extrapolated, 0u);
        EXPECT_GT(p.maxError, 0.f);
        ASSERT_GE(p.converged, stop);
        EXPECT_LE(p.converged - stop, 36u);
        EXPECT_EQ(p.replica.LastTick(), p.sent);
        for (auto binding : {box, door})
        {
            const auto pose = p.replica.Sample(binding.entity.id, 193).value();
            EXPECT_EQ(pose.transform.position, sim.State(binding)->position);
            const auto* auth = p.replica.World().GetComponent<ECS::TransformComponent>(binding.entity.id);
            ASSERT_NE(auth, nullptr);
            EXPECT_EQ(auth->transform.position, sim.State(binding)->position);
        }
        const auto prefix = std::string("client_") + std::to_string(p.client);
        RecordProperty(prefix + "_convergence_ticks", static_cast<int>(p.converged - stop));
        RecordProperty(prefix + "_peak_position_error", std::to_string(p.maxError));
    }
}

TEST(PhysicsNetwork, IdleViewsDoNotRequestRepairAndTimeoutRetriesAreBounded)
{
    RegisterPhysicsReplication();
    PhysicsReplicaView view;
    EXPECT_FALSE(view.PollResync(0));
    EXPECT_FALSE(view.PollResync(500));
    EXPECT_FALSE(view.PollResync(501, 1));
    EXPECT_FALSE(view.PollResync(516, 1));
    EXPECT_TRUE(view.PollResync(517, 1));
    EXPECT_FALSE(view.PollResync(518, 1));
    EXPECT_FALSE(view.PollResync(548, 1));
    EXPECT_TRUE(view.PollResync(549, 1));
}
#endif
} // namespace
} // namespace SagaEngine::ServerAuthority::Simulation
