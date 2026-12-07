// SPDX-License-Identifier: MPL-2.0
/// @file CSharpScriptHostLowLevelTests.hpp
/// @brief A C# system queries every object with one behavior and moves them
///        all in one pass; destroyed objects drop out of the query.

#pragma once

TEST(CSharpScriptHostLowLevelTests, SystemMovesEveryObjectWithTheBehavior)
{
    const auto packageRoot = CreateValidPackage(
        "saga_csharp_host_low_level_query",
        {kTransformReadWriteCapability, "Gameplay.World.FindEntity"});
    TestScriptWorld world;
    std::vector<ScriptLogEvent> logs;
    CSharpScriptHost host(HostOptions(&world, &logs));
    ScriptLifecycleService service(host);
    const auto loadResult = service.LoadPackage(MakePackageRequest(packageRoot));
    ASSERT_TRUE(loadResult.Succeeded()) << DescribeDiagnostics(loadResult.diagnostics);

    std::vector<ScriptInstanceHandle> instances;
    std::vector<ScriptEntityHandle> targets;
    for (int index = 0; index < 3; ++index)
    {
        const auto entity = world.CreateEntity("coin").entity;
        world.SetPosition(entity, {static_cast<float>(index), 0.0F, 0.0F});
        const auto instance = service.CreateInstance(
            MakeInstanceRequest(loadResult.package, "Game.QueryTargetBehavior", entity));
        ASSERT_TRUE(instance.Succeeded()) << DescribeDiagnostics(instance.diagnostics);
        instances.push_back(instance.instance);
        targets.push_back(entity);
    }
    const auto systemEntity = world.CreateEntity("game").entity;
    const auto system = service.CreateInstance(
        MakeInstanceRequest(loadResult.package, "Game.QueryMoverSystem", systemEntity));
    ASSERT_TRUE(system.Succeeded()) << DescribeDiagnostics(system.diagnostics);
    instances.push_back(system.instance);

    const auto first = service.UpdateInstances(instances, 0.5);
    ASSERT_TRUE(first.Succeeded()) << DescribeDiagnostics(first.diagnostics);
    for (std::size_t index = 0; index < targets.size(); ++index)
    {
        const auto position = world.Position(targets[index]);
        EXPECT_FLOAT_EQ(position.x, static_cast<float>(index)) << "order is creation order";
        EXPECT_FLOAT_EQ(position.y, 0.5F);
    }
    EXPECT_FLOAT_EQ(world.Position(systemEntity).y, 0.0F) << "the system's own object stays";

    ASSERT_TRUE(world.DestroyEntity(targets[1]).Succeeded());
    const auto second = service.UpdateInstances(instances, 0.5);
    ASSERT_TRUE(second.Succeeded()) << DescribeDiagnostics(second.diagnostics);
    EXPECT_FLOAT_EQ(world.Position(targets[0]).y, 1.0F);
    EXPECT_FLOAT_EQ(world.Position(targets[2]).y, 1.0F);

    std::vector<std::string> messages;
    for (const auto& log : logs)
        messages.push_back(log.message);
    EXPECT_EQ(messages, (std::vector<std::string>{"query:3", "query:2"}));
}

TEST(CSharpScriptHostLowLevelTests, QueryNeedsTheFindCapability)
{
    const auto packageRoot = CreateValidPackage(
        "saga_csharp_host_low_level_denied", {kTransformReadWriteCapability});
    TestScriptWorld world;
    CSharpScriptHost host(HostOptions(&world));
    ScriptLifecycleService service(host);
    const auto loadResult = service.LoadPackage(MakePackageRequest(packageRoot));
    ASSERT_TRUE(loadResult.Succeeded()) << DescribeDiagnostics(loadResult.diagnostics);
    const auto target = world.CreateEntity("coin").entity;
    ASSERT_TRUE(service.CreateInstance(
        MakeInstanceRequest(loadResult.package, "Game.QueryTargetBehavior", target)).Succeeded());
    const auto system = service.CreateInstance(MakeInstanceRequest(
        loadResult.package, "Game.QueryMoverSystem", world.CreateEntity("game").entity));
    ASSERT_TRUE(system.Succeeded()) << DescribeDiagnostics(system.diagnostics);

    const auto update = service.UpdateInstance(system.instance, 0.5);
    EXPECT_FALSE(update.Succeeded());
    EXPECT_FLOAT_EQ(world.Position(target).y, 0.0F);
}
