// SPDX-License-Identifier: MPL-2.0
/// @file EcsBench.cpp
/// @brief Reproducible query, buffered write and deferred migration workloads.

#include "SagaEngine/ECS/ArchetypeMigration.h"
#include "SagaEngine/ECS/ParallelSystemExecutor.h"
#include "SagaEngine/ECS/Query.h"
#include "SagaEngine/ECS/Components/TransformComponent.h"
#include "SagaEngine/ECS/StandardComponents.h"
#include "SagaEngine/Core/Threading/JobSystem.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdio>
#include <vector>

namespace {
using namespace SagaEngine::ECS;
struct Position { float x, y, z; };
struct Player {};
struct Hidden {};
struct Score { uint32_t value = 1; };

bool Measure(const char* name, size_t expected, const auto& run)
{
    using Clock = std::chrono::steady_clock;
    if (run() != expected) return false;
    std::array<double, 15> times{};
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

int main()
{
    SagaEngine::ECS::EnsureStandardComponentsRegistered();
    auto& types = SagaEngine::ECS::ComponentRegistry::Instance();
    types.Register<Position>(0x71910001, "BenchPosition");
    types.Register<Player>(0x71910002, "BenchPlayer");
    types.Register<Hidden>(0x71910003, "BenchHidden");
    types.Register<Score>(0x71910004, "BenchScore");
    return Run(1024) && Run(16384) ? 0 : 1;
}
