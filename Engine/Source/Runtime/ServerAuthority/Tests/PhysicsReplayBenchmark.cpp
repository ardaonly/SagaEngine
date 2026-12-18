// SPDX-License-Identifier: MPL-2.0
// Run explicitly in a quiet RelWithDebInfo build. This measures two in-process
// replicas, including packet headers but excluding transport and client CPU.
#if __has_include("SagaEngine/Replication/EcsSnapshotCodec.h")
#include "SagaEngine/ECS/Components/TransformComponent.h"
#include "SagaEngine/Replication/ReplicationManager.h"
#include "SagaEngine/ServerAuthority/Simulation/PhysicsAuthority.h"
#include "SagaEngine/ServerAuthority/Simulation/PhysicsReplicaView.h"
#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <stdexcept>

namespace SagaEngine::ServerAuthority::Simulation
{
namespace
{
using Clock = std::chrono::steady_clock;
constexpr unsigned Hz = 64, Warmup = 32, Samples = 128;
constexpr float Dt = 1.f / Hz;
constexpr double WarningMs = 14., DeadlineMs = 1000. / Hz;

struct Profile
{
    const char* name;
    float radius;
    bool sleep;
    float tolerance;
    bool indexed{};
};

struct Timings
{
    std::array<double, Samples> ms{};
    void Record(unsigned i, Clock::time_point start, Clock::time_point end)
    {
        ms[i] = std::chrono::duration<double, std::milli>(end - start).count();
    }
    void Print()
    {
        std::sort(ms.begin(), ms.end());
        std::printf(",%.5f,%.5f,%.5f", (ms[Samples/2-1] + ms[Samples/2]) * .5,
                    ms[(Samples*95+99)/100-1], ms[(Samples*99+99)/100-1]);
    }
};

struct Peer
{
    PhysicsReplicaView view;
    std::vector<std::uint8_t> packet;
    std::vector<ECS::EntityHandle> watched;
    unsigned bytes{}, updates{}, missing{};
    float peakError{};
};

struct ReplayResult
{
    Timings step, queries, replication, total;
    unsigned awake{}, warning{}, over{}, hits{};
    std::array<unsigned, 2> bytes{}, updates{}, missing{};
    std::array<float, 2> error{};
    std::array<Math::Vec3, Samples> poses{};
    void Print(unsigned count, Profile profile)
    {
        std::printf("physics_replay,%u,%s,%u,%u,%u,%u", count, profile.name, awake, hits, warning, over);
        for (unsigned k = 0; k < 2; ++k)
            std::printf(",%u,%u,%u,%.6f", bytes[k]*Hz/Samples, updates[k], missing[k], error[k]);
        step.Print();
        queries.Print();
        replication.Print();
        total.Print();
        std::puts("");
    }
};

void Require(bool ok, const char* reason)
{
    if (!ok) throw std::runtime_error(reason);
}

struct Command
{
    unsigned tick;
    float impulse;
};
constexpr std::array<Command, 4> Trace{{
    {Warmup + 1, .125f}, {Warmup + 33, -.25f},
    {Warmup + 65, .25f}, {Warmup + 97, -.25f}
}};

ReplayResult Replay(unsigned count, Profile profile)
{
    RegisterPhysicsReplication();
    ECS::WorldState world;
    PhysicsAuthority sim(world, {.capacity = count, .workers = 0, .gravity = 0, .tickRateHz = Hz});
    Replication::Interest::InterestManager interest({.viewRadius = profile.radius,
                                                     .cullRadius = profile.radius,
                                                     .useSpatialIndex = profile.indexed});
    Replication::ReplicationManager manager;
    manager.Initialize(2);
    manager.SetWorldState(&world);
    manager.SetInterestManager(&interest);
    std::array<Peer, 2> peers;
    std::array<ECS::EntityHandle, 2> observers{};
    PhysicsBinding probe;
    const int width = int(std::ceil(std::sqrt(double(count))));
    for (unsigned i = 0; i < count; ++i)
    {
        const int x = int(i) % width - width/2, z = int(i) / width - width/2;
        const auto entity = world.CreateEntity();
        const Math::Vec3 position{2.f*x, 0, 2.f*z};
        world.AddComponent<ECS::TransformComponent>(entity).transform.position = position;
        Physics::RigidBodyDesc desc;
        desc.shape = Physics::CollisionShape::Sphere(.35f);
        desc.allowSleep = profile.sleep;
        desc.linearDamping = 0;
        const bool moving = x%3 == 0 && z%3 == 0;
        if (moving) desc.velocity.z = .125f;
        const auto body = sim.Attach(entity, desc).value();
        if (x == 0 && z == 0) probe = body;
        if (!moving && profile.sleep) Require(sim.Sleep(body), "sleep failed");
        Require(sim.SetReplicated(body, true), "body registration failed");
        manager.RegisterEcsEntity(entity);
        for (int k = 0; k < 2; ++k)
        {
            const int dx = x - (k ? 1 : -1);
            if (!dx && !z) observers[k] = entity;
            // Compare the same inner area for all profiles, well inside both radii.
            if (dx*dx + z*z <= 4) peers[k].watched.push_back(entity);
        }
    }
    for (unsigned k = 0; k < 2; ++k)
    {
        const unsigned client = k + 1;
        manager.AddClient(client);
        interest.BindObserver(client, observers[k].id);
        Require(manager.BeginEcsReplication(client, observers[k]), "observer rejected");
        Require(manager.SetPositionTolerance(client, ReplicatedMotion::kTypeId,
                                             profile.tolerance, 8), "policy rejected");
    }

    ReplayResult result;
    std::vector<Physics::BodyId> overlaps;
    for (unsigned tick = 1; tick <= Warmup + Samples; ++tick)
    {
        const auto start = Clock::now();
        for (auto command : Trace)
            if (command.tick == tick)
                Require(sim.Impulse(probe, {command.impulse, 0, 0}), "impulse failed");
        Require(sim.Step(tick, Dt) == PhysicsTickResult::Advanced, "step failed");
        const auto stepped = Clock::now();
        const auto& scene = sim.Queries();
        unsigned hits = 0;
        for (int x = -4; x <= 4; x += 2)
        {
            const Math::Vec3 origin{float(x), 3, 0};
            hits += scene.Raycast(origin, {0, -1, 0}, 6).Hit();
            hits += scene.ShapeCast(Physics::CollisionShape::Sphere(.2f), origin,
                                    Math::Quat::Identity(), {0, -6, 0}).Hit();
        }
        hits += scene.OverlapSphere({}, 3.f, overlaps);
        const auto queried = Clock::now();
        manager.GatherZoneUpdates(Dt, tick);
        for (unsigned k = 0; k < 2; ++k)
        {
            auto& packet = peers[k].packet;
            packet.clear();
            manager.SendZoneUpdates(k + 1, [&](const auto* p, std::size_t n) {
                packet.assign(p, p + n);
                return true;
            });
        }
        const auto end = Clock::now();
        for (auto& peer : peers)
        {
            if (!peer.packet.empty())
                Require(peer.view.Receive(peer.packet) == Client::Replication::ApplyOutcome::Ok,
                        "replica rejected frame");
            if (tick <= Warmup) continue;
            peer.bytes += unsigned(peer.packet.size());
            peer.updates += !peer.packet.empty();
            for (const auto entity : peer.watched)
            {
                const auto local = peer.view.World().Resolve(entity.id);
                const auto* copy = peer.view.World().GetComponent<ECS::TransformComponent>(local);
                if (!copy || local.version != entity.version) { ++peer.missing; continue; }
                const auto* actual = world.GetComponent<ECS::TransformComponent>(entity);
                peer.peakError = std::max(peer.peakError,
                    (actual->transform.position - copy->transform.position).Length());
            }
        }
        if (tick <= Warmup) continue;
        const auto i = tick - Warmup - 1;
        result.step.Record(i, start, stepped);
        result.queries.Record(i, stepped, queried);
        result.replication.Record(i, queried, end);
        result.total.Record(i, start, end);
        result.warning += result.total.ms[i] > WarningMs;
        result.over += result.total.ms[i] > DeadlineMs;
        result.hits += hits;
        result.poses[i] = sim.State(probe)->position;
    }
    result.awake = sim.Queries().ActiveBodyCount();
    for (unsigned k = 0; k < 2; ++k)
    {
        result.bytes[k] = peers[k].bytes;
        result.updates[k] = peers[k].updates;
        result.missing[k] = peers[k].missing;
        result.error[k] = peers[k].peakError;
    }
    return result;
}

// Isolate the interest pass. Submit every transform as GatherZoneUpdates
// does, varying the moving fraction. Compare complete per-client sets off the clock.
TEST(PhysicsBudget, DISABLED_ObserverCosts)
{
    using namespace Replication::Interest;
    using Update = InterestManager::PositionUpdate;
    using Results = std::vector<std::vector<EntityId>>;
    std::puts("physics_interest,entities,mode,observers,radius_m,moving_pct,samples,mean_visible,"
              "update_p50_ms,update_p95_ms,update_p99_ms,query_p50_ms,query_p95_ms,query_p99_ms,"
              "total_p50_ms,total_p95_ms,total_p99_ms");
    for (unsigned count : {100u, 1000u, 10000u})
    for (unsigned clients : {2u, 32u, 128u})
    for (unsigned stride : {10u, 1u})
    {
        InterestManager scan({.cullRadius = 4.5f});
        InterestManager grid({.cullRadius = 4.5f, .useSpatialIndex = true});
        std::vector<Update> positions;
        const unsigned width = static_cast<unsigned>(std::ceil(std::sqrt(double(count))));
        for (unsigned i = 0; i < count; ++i)
        {
            const float x = 2.f * (float(i % width) - float(width / 2));
            const float z = 2.f * (float(i / width) - float(width / 2));
            positions.push_back({i + 1, Vector3{x, 0, z}});
        }
        for (unsigned c = 0; c < clients; ++c)
        {
            const auto entity = (c * 173u) % count + 1;
            scan.BindObserver(c + 1, entity);
            grid.BindObserver(c + 1, entity);
        }
        struct Cost { Timings update, query, total; };
        Cost linear, indexed;
        std::size_t visible{};
        for (unsigned tick = 0; tick < Warmup + Samples; ++tick)
        {
            for (unsigned i = 0; i < count; i += stride)
                positions[i].position->x += (tick / 32) % 2 ? -.125f : .125f;
            const auto measure = [&](InterestManager& manager, Cost& cost) {
                Results sets(clients);
                const auto start = Clock::now();
                manager.UpdateEntityPositions(positions);
                const auto updated = Clock::now();
                for (unsigned c = 0; c < clients; ++c)
                    sets[c] = manager.GetVisibleEntities(c + 1);
                const auto end = Clock::now();
                if (tick >= Warmup)
                {
                    cost.update.Record(tick - Warmup, start, updated);
                    cost.query.Record(tick - Warmup, updated, end);
                    cost.total.Record(tick - Warmup, start, end);
                }
                return sets;
            };
            Results a, b;
            if (tick % 2) { a = measure(scan, linear); b = measure(grid, indexed); }
            else { b = measure(grid, indexed); a = measure(scan, linear); }
            for (unsigned c = 0; c < clients; ++c)
            {
                std::sort(a[c].begin(), a[c].end());
                std::sort(b[c].begin(), b[c].end());
                ASSERT_EQ(a[c], b[c]) << "tick " << tick << " observer " << c;
                if (tick >= Warmup) visible += a[c].size();
            }
        }
        for (auto* cost : {&linear, &indexed})
        {
            std::printf("physics_interest,%u,%s,%u,4.5,%u,%u,%.3f", count,
                        cost == &linear ? "scan" : "grid", clients,
                        100u / stride, Samples, double(visible) / (Samples * clients));
            cost->update.Print();
            cost->query.Print();
            cost->total.Print();
            std::puts("");
        }
    }
}

TEST(PhysicsBudget, DISABLED_ReplayCosts)
{
    std::puts("physics_replay,bodies,profile,awake,hits,over14,overTick,"
              "Bps1,frames1,missing1,maxError1,Bps2,frames2,missing2,maxError2,"
              "step50,step95,step99,query50,query95,query99,net50,net95,net99,total50,total95,total99");
    for (const unsigned n : {100u, 1000u, 10000u})
    {
        constexpr Profile profiles[]{{"awake", 8.5f, false, 0}, {"sleep", 8.5f, true, 0},
                                     {"near", 4.5f, true, 0}, {"bounded", 4.5f, true, .02f},
                                     {"indexed", 4.5f, true, .02f, true}};
        std::array<ReplayResult, 5> results;
        for (unsigned j = 0; j < results.size(); ++j)
        {
            auto& r = results[j];
            r = Replay(n, profiles[j]);
            r.Print(n, profiles[j]);
            EXPECT_EQ(r.hits, results.front().hits);
            EXPECT_GT(r.hits, 0u);
            for (unsigned i = 0; i < Samples; ++i)
                ASSERT_LT((r.poses[i] - results.front().poses[i]).Length(), 1e-5f);
            for (unsigned k = 0; k < 2; ++k)
            {
                EXPECT_EQ(r.missing[k], 0u);
                EXPECT_LE(r.error[k], profiles[j].tolerance + 1e-5f);
                EXPECT_GT(r.updates[k], 0u);
            }
        }
        EXPECT_EQ(results[4].bytes, results[3].bytes);
        EXPECT_EQ(results[4].updates, results[3].updates);
        EXPECT_EQ(results[4].error, results[3].error);
        EXPECT_LT(results[1].awake, results[0].awake);
        for (unsigned k = 0; k < 2; ++k)
            EXPECT_LT(results[3].bytes[k], results[2].bytes[k]);
    }
}
} // namespace
} // namespace SagaEngine::ServerAuthority::Simulation
#endif
