// SPDX-License-Identifier: MPL-2.0
/// @file EcsBench.cpp
/// @brief Reproducible ECS workloads and opt-in large-world stress checks.

#include "SagaEngine/ECS/ArchetypeMigration.h"
#include "SagaEngine/ECS/ParallelSystemExecutor.h"
#include "SagaEngine/ECS/Query.h"
#include "SagaEngine/ECS/Components/EntityStateComponent.h"
#include "SagaEngine/ECS/Components/TransformComponent.h"
#include "SagaEngine/ECS/StandardComponents.h"
#include "SagaEngine/Core/Threading/JobSystem.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdio>
#include <string_view>
#include <vector>

namespace {
using namespace SagaEngine::ECS;
struct Position { float x, y, z; };
struct Player {};
struct Hidden {};
struct Score { uint32_t value = 1; };

template<std::size_t Samples = 15>
bool Measure(const char* name, size_t expected, const auto& run)
{
    using Clock = std::chrono::steady_clock;
    if (run() != expected) return false;
    std::array<double, Samples> times{};
    for (auto& time : times)
    {
        const auto start = Clock::now();
        const auto count = run();
        time = std::chrono::duration<double, std::micro>(Clock::now() - start).count();
        if (count != expected) return false;
    }
    std::sort(times.begin(), times.end());
    std::printf("%-20s median %9.2f us  rows %zu\n", name, times[times.size() / 2], expected);
    return true;
}

bool MeasureTransforms(unsigned count)
{
    WorldState world;
    std::vector<EntityHandle> order;
    for (unsigned i = 0; i < count; ++i)
    {
        const auto entity = world.CreateEntity();
        order.push_back(entity);
        world.AddComponent<TransformComponent>(entity).transform.position.x = float(i);
        if (i % 32 && !world.SetParent(entity, order[i - i % 32])) return false;
    }
    SagaEngine::Core::JobSystem worker(1);
    const auto reference = world.WorldTransforms();
    std::vector<SagaEngine::Math::AffineTransform> rows;
    for (auto entity : order) rows.push_back(reference.at(entity.id));
    if (world.WorldTransforms(order, &worker) != rows || world.WorldTransforms(order) != rows) return false;
    return Measure("ordered serial", count, [&] { return world.WorldTransforms(order).size(); }) &&
           Measure("ordered runtime", count, [&] { return world.WorldTransforms(order, &worker).size(); });
}

bool Stress(unsigned count)
{
    using Clock = std::chrono::steady_clock;
    WorldState world;
    std::vector<EntityHandle> actors(count);
    const auto spawn = [&](unsigned i) {
        const auto actor = world.CreateEntity();
        world.AddComponent<TransformComponent>(actor).transform.position.x = float(i);
        world.AddComponent<EntityStateComponent>(actor);
        if (i % 4 == 0) world.AddComponent<Player>(actor);
        if (i % 16 == 0) world.AddComponent<Hidden>(actor);
        actors[i] = actor;
    };

    std::printf("stress %u entities, 1 warmup + 5 timed runs\n", count);
    const auto start = Clock::now();
    for (unsigned i = 0; i < count; ++i) spawn(i);
    const auto elapsed = std::chrono::duration<double, std::milli>(Clock::now() - start);
    const auto storage = world.DenseStorage();
    const auto components = world.TotalComponents();
    std::printf("spawn %.2f ms, %u components\n", elapsed.count(), components);
    std::printf("dense arrays only: %zu payload + %zu metadata / %zu reserved bytes\n",
                storage.payloadBytes, storage.metadataBytes, storage.reservedBytes);
    if (world.EntityCount() != count || components != 2 * count + count / 4 + count / 16) return false;

    Query all(&world), active(&world);
    all.WithComponent<TransformComponent>();
    active.WithComponent<TransformComponent>().WithTag<Player>().WithoutTag<Hidden>();
    std::vector<EntityHandle> rows;
    const auto visible = count * 3 / 16;
    if (!Measure<5>("all transforms", count, [&] { return all.Collect(rows).matched; }) ||
        !Measure<5>("filtered players", visible, [&] { return active.Collect(rows).matched; }))
        return false;
    QueryCache cache;
    if (active.Collect(cache).cacheHit || !std::ranges::equal(rows, cache.Rows())) return false;
    if (!Measure<5>("cache hits x1000", 1000, [&] {
        for (unsigned i = 0; i < 1000; ++i)
            if (!active.Collect(cache).cacheHit) return 0u;
        return 1000u;
    })) return false;

    // check both sides of the recent write window with the same world
    const auto changes = [&](const char* name, unsigned writes) {
        const auto cursor = world.Changes();
        for (unsigned i = 0; i < writes; ++i)
        {
            const auto entity = actors[i * (count / writes)];
            world.GetComponent<TransformComponent>(entity)->transform.position.y += 1;
            if (!world.MarkModified<TransformComponent>(entity)) return false;
        }
        Query changed(&world);
        changed.ChangedSince<TransformComponent>(cursor);
        QueryStats stats;
        if (!Measure<5>(name, writes, [&] {
            stats = changed.Collect(rows);
            return stats.matched;
        })) return false;
        std::printf("  candidates %zu\n", stats.candidates);
        for (unsigned i = 0; i < writes; ++i)
            if (rows[i] != actors[i * (count / writes)]) return false;
        return true;
    };
    if (!changes("changed 256", 256) || !changes("changed 512", 512) ||
        !changes("changed 513", 513) || !changes("changed 1 percent", count / 100)) return false;

    const auto batch = count / 100;
    if (!Measure<5>("add/remove score", batch * 2, [&] {
        const auto before = world.Changes();
        for (unsigned i = 0; i < batch; ++i) world.AddComponent<Score>(actors[i * 100], {i});
        for (unsigned i = 0; i < batch; ++i) world.RemoveComponent<Score>(actors[i * 100]);
        return world.Changes().revision - before.revision;
    }) || !active.Collect(cache).cacheHit) return false;

    if (!Measure<5>("destroy/respawn", batch, [&] {
        for (unsigned i = 0; i < count; i += 100)
        {
            const auto old = actors[i];
            if (!world.DestroyEntity(old)) return 0u;
            spawn(i);
            if (world.IsValid(old) || !world.IsValid(actors[i])) return 0u;
        }
        return batch;
    })) return false;
    if (active.Collect(cache).cacheHit || cache.Rows().size() != visible ||
        world.EntityCount() != count || world.TotalComponents() != components) return false;
    std::size_t row = 0;
    for (unsigned i = 0; i < count; i += 4)
        if (i % 16 && cache.Rows()[row++] != actors[i]) return false;
    return Measure<5>("after recycling", count, [&] { return all.Collect(rows).matched; }) &&
           std::ranges::equal(rows, actors);
}

bool Run(unsigned count)
{
    WorldState world;
    std::vector<EntityHandle> actors;
    for (unsigned i = 0; i < count; ++i)
    {
        const auto actor = world.CreateEntity();
        actors.push_back(actor);
        world.AddComponent<Position>(actor, {float(i), 0, 0});
        if (i % 4 == 0) world.AddComponent<Player>(actor);
        if (i % 16 == 0) world.AddComponent<Hidden>(actor);
    }
    const auto cursor = world.Changes();
    for (unsigned i = 0; i < count; i += 64)
        if (!world.MarkModified<Position>(actors[i])) return false;

    std::printf("%u entities\n", count);
    if (!MeasureTransforms(count)) return false;
    const auto storage = world.DenseStorage();
    std::printf("dense arrays: %zu payload + %zu metadata / %zu reserved bytes\n",
                storage.payloadBytes, storage.metadataBytes, storage.reservedBytes);
    Query dense(&world), active(&world), changed(&world);
    dense.WithComponent<Position>();
    active.WithComponent<Position>().WithTag<Player>().WithoutTag<Hidden>();
    changed.ChangedSince<Position>(cursor);
    if (!Measure("all positions", count, [&] { return dense.Handles().size(); }) ||
        !Measure("visible players", count * 3 / 16, [&] { return active.Handles().size(); }) ||
        !Measure("dirty positions", count / 64, [&] { return changed.Handles().size(); }))
        return false;

    std::vector<EntityHandle> rows;
    if (!Measure("reused output", count * 3 / 16, [&] { return active.Collect(rows).matched; }) ||
        !Measure("typed world query", count / 4, [&] { return world.Query<Player, Position>().size(); }))
        return false;
    if (active.Collect(rows).candidates != count / 4 || rows != active.Handles()) return false;
    QueryCache cache;
    if (active.Collect(cache).cacheHit || !active.Collect(cache).cacheHit ||
        !std::ranges::equal(rows, cache.Rows())) return false;
    if (!Measure("cached membership", count * 3 / 16, [&] { return active.Collect(cache).matched; }))
        return false;
    ParallelSystemExecutor schedule(world);
    const auto move = schedule.AddBuffered("move one", SystemAccess{}.Writes<Position>(),
        [&](SystemCommandBuffer& commands, double) {
            auto position = *commands.Get<Position>(actors.front());
            position.x += 1;
            commands.Set(actors.front(), position);
            return true;
        });
    constexpr unsigned moves = 32;
    if (move == ParallelSystemHandle::kInvalid ||
        !Measure("buffered move x32", moves, [&] {
            const auto revision = world.Changes().revision;
            for (unsigned i = 0; i < moves; ++i)
                if (!schedule.Execute(1.0 / 60)) return uint64_t{0};
            return world.Changes().revision - revision;
        })) return false;

    const auto score = GetComponentTypeId<Score>();
    ArchetypeMigrator migrator(world);
    world.AddComponent<Score>(actors.front());
    world.RemoveComponent<Score>(actors.front());
    const auto hash = world.Hash();
    const auto roundTrip = [&](bool useDefault) {
        for (const auto actor : actors)
        {
            if (useDefault) migrator.EnqueueAdd(actor, score);
            else migrator.EnqueueAdd<Score>(actor, Score{actor.id});
            migrator.EnqueueRemove(actor, score);
        }
        return migrator.FlushDeferred();
    };
    return Measure("add/remove default", count * 2, [&] { return roundTrip(true); }) &&
           Measure("add/remove typed", count * 2, [&] { return roundTrip(false); }) &&
           world.Hash() == hash;
}
} // namespace

int main(int argc, char** argv)
{
    SagaEngine::ECS::EnsureStandardComponentsRegistered();
    auto& types = SagaEngine::ECS::ComponentRegistry::Instance();
    types.Register<Position>(0x71910001, "BenchPosition");
    types.Register<Player>(0x71910002, "BenchPlayer");
    types.Register<Hidden>(0x71910003, "BenchHidden");
    types.Register<Score>(0x71910004, "BenchScore");
    if (argc == 1) return Run(1024) && Run(16384) ? 0 : 1;
    if (std::string_view(argv[1]) == "--stress")
    {
        const auto check = [](unsigned count) {
            if (Stress(count)) return true;
            std::fprintf(stderr, "ECS stress check failed at %u entities\n", count);
            return false;
        };
        if (argc == 2) return check(100000) && check(1000000) ? 0 : 1;
        if (argc == 3 && std::string_view(argv[2]) == "100000") return check(100000) ? 0 : 1;
        if (argc == 3 && std::string_view(argv[2]) == "1000000") return check(1000000) ? 0 : 1;
    }
    std::fprintf(stderr, "Usage: SagaEcsBench [--stress [100000|1000000]]\n");
    return 2;
}
