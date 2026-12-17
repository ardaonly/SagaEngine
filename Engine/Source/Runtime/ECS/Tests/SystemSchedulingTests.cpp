// SPDX-License-Identifier: MPL-2.0
/// @file SystemSchedulingTests.cpp
/// @brief Dependency ordering, isolated command recording and deterministic playback.

#include "SagaEngine/ECS/ParallelSystemExecutor.h"

#include <gtest/gtest.h>

#include <chrono>
#include <future>
#include <limits>
#include <thread>

namespace SagaEngine::ECS {
namespace {

struct Points { int value; };
struct Lives { int value; };
struct Winner {};

class SystemSchedulingTests : public ::testing::Test
{
protected:
    void SetUp() override
    {
        auto& types = ComponentRegistry::Instance();
        if (!types.IsRegistered<Points>()) types.Register<Points>(0x71700101, "SchedulePoints");
        if (!types.IsRegistered<Lives>()) types.Register<Lives>(0x71700102, "ScheduleLives");
        if (!types.IsRegistered<Winner>()) types.Register<Winner>(0x71700103, "ScheduleWinner");
    }

    WorldState world;
    ParallelSystemExecutor schedule{world};
};

TEST_F(SystemSchedulingTests, DependenciesOverridePriorityAndTiesFollowRegistration)
{
    std::vector<int> order;
    auto step = [&](int value) {
        return [&, value](double) { order.push_back(value); return true; };
    };
    const auto last = schedule.AddSerial("last", step(4), -10);
    const auto a = schedule.AddSerial("a", step(2));
    const auto b = schedule.AddSerial("b", step(3));
    const auto first = schedule.AddSerial("first", step(1), -1);
    ASSERT_TRUE(schedule.AddDependency(b, last));
    ASSERT_TRUE(schedule.AddDependency(b, last));
    ASSERT_TRUE(schedule.Execute(0.25));
    EXPECT_EQ(order, (std::vector<int>{1, 2, 3, 4}));
    order.clear();
    ASSERT_TRUE(schedule.AddDependency(b, a));
    ASSERT_TRUE(schedule.Execute(0.5));
    EXPECT_EQ(order, (std::vector<int>{1, 3, 4, 2}));
    EXPECT_FALSE(schedule.AddDependency(first, first));
}

TEST_F(SystemSchedulingTests, RejectsCyclesBeforeExecutingAnySystemAndRejectsStaleEdges)
{
    int calls = 0;
    auto step = [&](double) { ++calls; return true; };
    const auto a = schedule.AddSerial("a", step);
    const auto b = schedule.AddSerial("b", step);
    ASSERT_NE(schedule.AddSerial("independent", step), ParallelSystemHandle::kInvalid);
    ASSERT_TRUE(schedule.AddDependency(a, b));
    ASSERT_TRUE(schedule.AddDependency(b, a));
    EXPECT_FALSE(schedule.Execute(1));
    EXPECT_EQ(calls, 0);
    schedule.Reset();
    const auto fresh = schedule.AddSerial("fresh", step);
    EXPECT_FALSE(schedule.AddDependency(a, fresh));
    EXPECT_FALSE(schedule.AddDependency(ParallelSystemHandle::kInvalid, fresh));
    EXPECT_FALSE(schedule.Execute(-1));
    EXPECT_FALSE(schedule.Execute(std::numeric_limits<double>::quiet_NaN()));
    EXPECT_TRUE(schedule.Execute(0));
    EXPECT_EQ(calls, 1);
}

TEST_F(SystemSchedulingTests, ReadsAndWritesRespectConflictsAndExplicitBarriers)
{
    const auto entity = world.CreateEntity();
    world.AddComponent<Points>(entity, {1});
    auto increment = [&](SystemCommandBuffer& commands, double) {
        const auto old = commands.Get<Points>(entity)->value;
        commands.Set(entity, Points{old + 1});
        return commands.Get<Points>(entity)->value == old;
    };
    const auto first = schedule.AddBuffered("first", SystemAccess{}.Writes<Points>(), increment);
    const auto second = schedule.AddBuffered("second", SystemAccess{}.Writes<Points>(), increment);
    int read = 0;
    const auto reader = schedule.AddBuffered("read", SystemAccess{}.Reads<Points>(),
        [&](SystemCommandBuffer& commands, double) {
            read = commands.Get<Points>(entity)->value;
            return true;
        });
    ASSERT_NE(first, ParallelSystemHandle::kInvalid);
    ASSERT_NE(second, ParallelSystemHandle::kInvalid);
    ASSERT_NE(reader, ParallelSystemHandle::kInvalid);
    ASSERT_TRUE(schedule.Execute(1));
    EXPECT_EQ(read, 3);
    ASSERT_TRUE(schedule.AddDependency(reader, second));
    ASSERT_TRUE(schedule.Execute(1));
    EXPECT_EQ(read, 4);
    EXPECT_EQ(world.GetComponent<Points>(entity)->value, 5);
}

TEST_F(SystemSchedulingTests, ExplicitDependencyStopsAnOtherwiseIndependentSuccessor)
{
    bool ran = false;
    const auto after = schedule.AddBuffered("after", SystemAccess{}.Reads<Lives>(),
        [&](SystemCommandBuffer&, double) { ran = true; return true; });
    const auto before = schedule.AddBuffered("before", SystemAccess{}.Reads<Points>(),
        [](SystemCommandBuffer&, double) { return false; });
    ASSERT_TRUE(schedule.AddDependency(before, after));
    EXPECT_FALSE(schedule.Execute(0));
    EXPECT_FALSE(ran);
}

TEST_F(SystemSchedulingTests, WorkersRecordIndependentlyButPublishInRegistrationOrder)
{
    Core::JobSystem jobs(2);
    Core::TaskGraph graph(jobs);
    ParallelSystemExecutor parallel(world, &graph);
    const auto owner = std::this_thread::get_id();
    const auto entity = world.CreateEntity();
    std::vector<ComponentTypeId> events;
    ASSERT_NE(world.Observers().RegisterGlobal(ComponentEvent::Added, [&](auto, auto type, auto) {
        EXPECT_EQ(owner, std::this_thread::get_id());
        events.push_back(type);
    }), 0u);
    std::promise<void> recorded;
    auto ready = recorded.get_future();
    const auto a = parallel.AddBuffered("points", SystemAccess{}.Writes<Points>(),
        [&](SystemCommandBuffer& commands, double) {
            if (ready.wait_for(std::chrono::seconds(3)) != std::future_status::ready) return false;
            commands.Set(entity, Points{7});
            return std::this_thread::get_id() != owner;
        });
    const auto b = parallel.AddBuffered("lives", SystemAccess{}.Writes<Lives>(),
        [&](SystemCommandBuffer& commands, double) {
            commands.Set(entity, Lives{2});
            recorded.set_value();
            return std::this_thread::get_id() != owner;
        });
    ASSERT_NE(a, ParallelSystemHandle::kInvalid);
    ASSERT_NE(b, ParallelSystemHandle::kInvalid);
    ASSERT_TRUE(parallel.Execute(1.0 / 60));
    EXPECT_EQ(graph.NodeCount(), 0u);
    EXPECT_TRUE(events.empty());
    world.DispatchComponentEvents();
    EXPECT_EQ(events, (std::vector<ComponentTypeId>{GetComponentTypeId<Points>(), GetComponentTypeId<Lives>()}));
    WorldState reference;
    const auto target = reference.CreateEntity();
    reference.AddComponent<Points>(target, {7});
    reference.AddComponent<Lives>(target, {2});
    EXPECT_EQ(world.Hash(), reference.Hash());
}

TEST_F(SystemSchedulingTests, RepeatedParallelBatchesMatchSerialStateAfterRejectedTick)
{
    Core::JobSystem jobs(2);
    Core::TaskGraph graph(jobs);
    ParallelSystemExecutor parallel(world, &graph);
    WorldState reference;
    const auto actor = world.CreateEntity();
    const auto other = reference.CreateEntity();
    int tick = 0;
    ASSERT_NE(parallel.AddBuffered("points", SystemAccess{}.Writes<Points>(),
        [&](SystemCommandBuffer& commands, double) {
            if (tick % 2 == 0) commands.Set(actor, Points{tick});
            return tick != 8;
        }), ParallelSystemHandle::kInvalid);
    ASSERT_NE(parallel.AddBuffered("lives", SystemAccess{}.Writes<Lives>(),
        [&](SystemCommandBuffer& commands, double) {
            if (tick % 3 == 0) commands.Set(actor, Lives{tick});
            return true;
        }), ParallelSystemHandle::kInvalid);
    for (; tick < 64; ++tick)
    {
        ASSERT_EQ(parallel.Execute(1.0 / 60), tick != 8);
        const auto stats = parallel.LastExecution();
        EXPECT_EQ(stats.workerBatches, 1u);
        EXPECT_EQ(stats.batches, 1u);
        std::size_t writes = 0;
        if (tick != 8 && tick % 2 == 0) { reference.AddComponent<Points>(other, {tick}); ++writes; }
        if (tick % 3 == 0) { reference.AddComponent<Lives>(other, {tick}); ++writes; }
        EXPECT_EQ(stats.publishedCommands, writes);
        EXPECT_EQ(stats.inPlaceBatches, tick > 0 && writes ? 1u : 0u);
        EXPECT_EQ(world.Hash(), reference.Hash()) << tick;
    }
    parallel.Reset();
    EXPECT_EQ(parallel.LastExecution().batches, 0u);
}

TEST_F(SystemSchedulingTests, FailedWorkerDiscardsPeersAndSkipsSuccessors)
{
    Core::JobSystem jobs(2);
    Core::TaskGraph graph(jobs);
    ParallelSystemExecutor parallel(world, &graph);
    const auto entity = world.CreateEntity();
    const auto before = world.Changes();
    bool fail = true;
    bool ran = false;
    ASSERT_NE(parallel.AddBuffered("one", SystemAccess{}.Writes<Points>(),
        [&](SystemCommandBuffer& commands, double) {
            commands.Set(entity, Points{42});
            return true;
        }), ParallelSystemHandle::kInvalid);
    ASSERT_NE(parallel.AddBuffered("two", SystemAccess{}.Writes<Lives>(),
        [&](SystemCommandBuffer& commands, double) {
            if (fail) throw std::logic_error("failed update");
            commands.Set(entity, Lives{1});
            return true;
        }), ParallelSystemHandle::kInvalid);
    ASSERT_NE(parallel.AddSerial("later", [&](double) { ran = true; return true; }),
        ParallelSystemHandle::kInvalid);
    EXPECT_FALSE(parallel.Execute(1));
    EXPECT_EQ(before.revision, world.Changes().revision);
    EXPECT_FALSE(ran);
    EXPECT_FALSE(world.HasComponent<Points>(entity));
    fail = false;
    ASSERT_TRUE(parallel.Execute(1));
    EXPECT_TRUE(ran);
    EXPECT_EQ(world.GetComponent<Points>(entity)->value, 42);
}

TEST_F(SystemSchedulingTests, StructuralChangesAreDeferredWhileIterating)
{
    const auto parent = world.CreateEntity();
    const auto child = world.CreateEntity();
    world.AddComponent<Points>(child, {10});
    ASSERT_NE(schedule.AddBuffered("issue", SystemAccess{}.Structural(),
        [&](SystemCommandBuffer& commands, double) {
            for (auto h : commands.Query<Points>())
            {
                commands.SetParent(h, parent);
                commands.Remove<Points>(h);
                commands.Set(h, Winner{});
                commands.Create(Lives{3}, Points{1});
            }
            return commands.Get<Points>(child) != nullptr && commands.Query<Lives>().empty();
        }), ParallelSystemHandle::kInvalid);
    ASSERT_TRUE(schedule.Execute(0));
    EXPECT_EQ(world.Parent(child), parent);
    EXPECT_TRUE(world.HasTag<Winner>(child));
    EXPECT_FALSE(world.HasComponent<Points>(child));
    EXPECT_EQ((world.Query<Points, Lives>().size()), 1u);
    schedule.Reset();
    ASSERT_NE(schedule.AddBuffered("cleanup", SystemAccess{}.Structural(),
        [&](SystemCommandBuffer& commands, double) {
            commands.DestroySubtree(parent);
            return true;
        }), ParallelSystemHandle::kInvalid);
    EXPECT_TRUE(schedule.Execute(0));
    EXPECT_FALSE(world.IsValid(child));
    EXPECT_EQ(world.EntityCount(), 1u);
}

TEST_F(SystemSchedulingTests, ExistingValuesPublishInOrderWithoutMovingStorage)
{
    const auto actor = world.CreateEntity();
    world.AddComponent<Points>(actor, {1});
    world.AddComponent<Lives>(actor, {2});
    ASSERT_TRUE(world.AddTag<Winner>(actor));
    const auto* storage = world.GetComponent<Points>(actor);
    std::vector<ComponentTypeId> events;
    ASSERT_NE(world.Observers().RegisterGlobal(ComponentEvent::Modified, [&](auto id, auto type, auto) {
        EXPECT_EQ(id, actor.id);
        events.push_back(type);
    }), 0u);
    const auto before = world.Changes();
    ASSERT_NE(schedule.AddBuffered("score", SystemAccess{}.Writes<Points, Lives, Winner>(),
        [&](SystemCommandBuffer& commands, double) {
            commands.Set(actor, Points{5});
            commands.Set(actor, Winner{});
            commands.Set(actor, Points{5});
            commands.Set(actor, Lives{3});
            commands.Set(actor, Points{7});
            return commands.Get<Points>(actor)->value == 1;
        }), ParallelSystemHandle::kInvalid);
    ASSERT_TRUE(schedule.Execute(0));
    EXPECT_EQ(schedule.LastExecution().inPlaceBatches, 1u);
    EXPECT_EQ(schedule.LastExecution().publishedCommands, 5u);
    ASSERT_EQ(world.GetComponent<Points>(actor), storage);
    EXPECT_EQ(storage->value, 7);
    EXPECT_EQ(world.GetComponent<Lives>(actor)->value, 3);
    EXPECT_EQ(world.Changes().revision, before.revision + 3);
    EXPECT_TRUE(world.ChangedSince(actor, GetComponentTypeId<Points>(), before));
    EXPECT_FALSE(world.ChangedSince(actor, GetComponentTypeId<Winner>(), before));
    EXPECT_TRUE(events.empty());
    world.DispatchComponentEvents();
    EXPECT_EQ(events, (std::vector<ComponentTypeId>{
        GetComponentTypeId<Points>(), GetComponentTypeId<Lives>(), GetComponentTypeId<Points>()}));
}

TEST_F(SystemSchedulingTests, MixedBatchNeverPublishesAnOverwriteBeforeTheDraftSucceeds)
{
    const auto actor = world.CreateEntity();
    world.AddComponent<Points>(actor, {1});
    const auto before = world.Changes();
    int modified = 0;
    ASSERT_NE(world.Observers().Observe<Points>(ComponentEvent::Modified,
        [&](EntityHandle h) { EXPECT_EQ(h, actor); ++modified; }), 0u);
    bool reject = true;
    ASSERT_NE(schedule.AddBuffered("award", SystemAccess{}.Writes<Points, Lives, Winner>(),
        [&](SystemCommandBuffer& commands, double) {
            commands.Set(actor, Points{9});
            commands.Set(actor, Lives{2});
            if (reject) commands.Remove<Winner>(actor);
            return true;
        }), ParallelSystemHandle::kInvalid);
    EXPECT_FALSE(schedule.Execute(0));
    EXPECT_EQ(world.Changes().revision, before.revision);
    EXPECT_EQ(world.GetComponent<Points>(actor)->value, 1);
    EXPECT_FALSE(world.HasComponent<Lives>(actor));
    world.DispatchComponentEvents();
    EXPECT_EQ(modified, 0);
    reject = false;
    ASSERT_TRUE(schedule.Execute(0));
    EXPECT_EQ(schedule.LastExecution().inPlaceBatches, 0u);
    EXPECT_EQ(world.Changes().revision, before.revision + 2);
    world.DispatchComponentEvents();
    EXPECT_EQ(modified, 1);
    ASSERT_TRUE(schedule.Execute(0));
    EXPECT_EQ(schedule.LastExecution().inPlaceBatches, 1u);
    EXPECT_EQ(world.Changes().revision, before.revision + 2);
    world.DispatchComponentEvents();
    EXPECT_EQ(modified, 1);
}

TEST_F(SystemSchedulingTests, RecycledTargetRollsBackTheWholeBatchAndObserverEvents)
{
    const auto old = world.CreateEntity();
    world.AddComponent<Points>(old, {1});
    const auto hash = world.Hash();
    int notified = 0;
    ASSERT_NE(world.Observers().Observe<Points>(ComponentEvent::Removed,
        [&](EntityHandle) { ++notified; }), 0u);
    ASSERT_NE(schedule.AddBuffered("replace", SystemAccess{}.Structural(),
        [&](SystemCommandBuffer& commands, double) {
            commands.Destroy(old);
            commands.Create(Points{2});
            commands.Set(old, Points{3});
            return true;
        }), ParallelSystemHandle::kInvalid);
    EXPECT_FALSE(schedule.Execute(1));
    world.DispatchComponentEvents();
    EXPECT_EQ(notified, 0);
    EXPECT_EQ(world.Hash(), hash);
    EXPECT_TRUE(world.IsValid(old));
}

TEST_F(SystemSchedulingTests, RejectsUndeclaredAccessAndForeignHandles)
{
    WorldState other;
    const auto foreign = other.CreateEntity();
    const auto local = world.CreateEntity();
    const auto attempt = [&](SystemAccess access, auto step) {
        schedule.Reset();
        ASSERT_NE(schedule.AddBuffered("invalid", std::move(access), step), ParallelSystemHandle::kInvalid);
        EXPECT_FALSE(schedule.Execute(1));
        EXPECT_EQ(world.TotalComponents(), 0u);
    };
    attempt(SystemAccess{}.Reads<Points>(), [&](auto& c, double) { c.Set(local, Points{}); return true; });
    attempt({}, [&](SystemCommandBuffer& c, double) { (void)c.Query<Lives>(); return true; });
    attempt(SystemAccess{}.Writes<Points>(), [&](auto& c, double) { c.Destroy(local); return true; });
    attempt(SystemAccess{}.Structural(), [&](auto& c, double) { c.Destroy(foreign); return true; });
}

TEST_F(SystemSchedulingTests, LegacyUpdatesStayOnCallerThreadAndCannotReenter)
{
    struct Legacy final : System<Legacy>
    {
        std::thread::id thread;
        float dt{};
        void OnSystemInit() override {}
        void OnSystemShutdown() override {}
        void OnSystemUpdate(float delta) override
        {
            thread = std::this_thread::get_id();
            dt = delta;
            (void)m_World->CreateEntity();
        }
    } legacy;
    ASSERT_NE(schedule.AddSystem("legacy", &legacy), ParallelSystemHandle::kInvalid);
    ASSERT_NE(schedule.AddSerial("check", [&](double) {
        schedule.Reset();
        return !schedule.Execute(0);
    }), ParallelSystemHandle::kInvalid);
    EXPECT_TRUE(schedule.Execute(0.25));
    EXPECT_EQ(schedule.SystemCount(), 2u);
    EXPECT_EQ(world.EntityCount(), 1u);
    EXPECT_EQ(legacy.thread, std::this_thread::get_id());
    EXPECT_FLOAT_EQ(legacy.dt, 0.25f);
}

} // namespace
} // namespace SagaEngine::ECS
