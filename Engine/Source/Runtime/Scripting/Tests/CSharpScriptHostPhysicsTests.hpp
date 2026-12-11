// SPDX-License-Identifier: MPL-2.0
/// @file CSharpScriptHostPhysicsTests.hpp
/// @brief A C# behavior drives its own body, casts rays and changes a lamp.

#pragma once

#include <algorithm>

namespace
{

constexpr const char* kPhysicsCapability = "World.Physics.ReadWrite";

struct PhysicsScriptRun
{
    std::vector<std::string> logs;
    ScriptHostOperationResult lastUpdate;
    ScriptEntityHandle self;
    ScriptEntityHandle lamp;
};

/// Runs PhysicsAndLightScript once on a hero at the origin, with a lamp and a
/// wall five meters along +X.
PhysicsScriptRun RunPhysicsScript(const char* packageName,
                                  const std::vector<std::string>& capabilities,
                                  TestScriptWorld& world)
{
    PhysicsScriptRun run;
    std::vector<ScriptLogEvent> logs;
    CSharpScriptHost host(HostOptions(&world, &logs));
    ScriptLifecycleService service(host);
    const auto loadResult =
        service.LoadPackage(MakePackageRequest(CreateValidPackage(packageName, capabilities)));
    EXPECT_TRUE(loadResult.Succeeded()) << DescribeDiagnostics(loadResult.diagnostics);
    run.self = world.CreateEntity("hero").entity;
    run.lamp = world.CreateEntity("lamp").entity;
    const auto wall = world.CreateEntity("wall").entity;
    EXPECT_TRUE(world.SetPosition(wall, ScriptVector3{5.0F, 0.0F, 0.0F}).succeeded);

    const auto instance = service.CreateInstance(
        MakeInstanceRequest(loadResult.package, "Game.PhysicsAndLightScript", run.self));
    EXPECT_TRUE(instance.Succeeded()) << DescribeDiagnostics(instance.diagnostics);
    EXPECT_TRUE(service.StartInstance(instance.instance).Succeeded());
    run.lastUpdate = service.UpdateInstance(instance.instance, 0.016);
    for (const auto& log : logs)
        run.logs.push_back(log.message);
    return run;
}

} // namespace

TEST(CSharpScriptHostPhysicsTests, BehaviorDrivesItsBodyAndChangesALamp)
{
    TestScriptWorld world;
    const auto run = RunPhysicsScript("saga_csharp_host_physics",
        {kTransformReadWriteCapability, "World.Appearance.ReadWrite",
         "Gameplay.World.FindEntity", kPhysicsCapability},
        world);
    ASSERT_TRUE(run.lastUpdate.Succeeded()) << DescribeDiagnostics(run.lastUpdate.diagnostics);

    EXPECT_FLOAT_EQ(world.Velocity(run.self).y, 2.0F);
    // Scripts speak degrees per second; the world gets radians.
    EXPECT_NEAR(world.AngularVelocity(run.self).y, 3.14159265F, 1.0e-5F);

    using SagaEngine::Scripting::ScriptForceMode;
    const auto& pushes = world.Pushes(run.self);
    ASSERT_EQ(pushes.size(), 3U);
    EXPECT_EQ(pushes[0].first, ScriptForceMode::Force);
    EXPECT_FLOAT_EQ(pushes[0].second.y, 10.0F);
    EXPECT_EQ(pushes[1].first, ScriptForceMode::Impulse);
    EXPECT_FLOAT_EQ(pushes[1].second.z, 4.0F);
    EXPECT_EQ(pushes[2].first, ScriptForceMode::Torque);
    EXPECT_FLOAT_EQ(pushes[2].second.x, 1.0F);

    // The object's own ray passes through the object; the world ray ignores nothing.
    EXPECT_EQ(world.RayIgnores(), (std::vector<std::uint64_t>{run.self.value, 0U}));

    const auto light = world.Light(run.lamp);
    EXPECT_FLOAT_EQ(light.color.g, 0.5F);
    EXPECT_FLOAT_EQ(light.intensity, 3.0F);
    EXPECT_FLOAT_EQ(light.range, 12.0F);
    EXPECT_FLOAT_EQ(light.outerConeDegrees, 60.0F);
    // The soft edge keeps its share of the cone: 30 of 45 becomes 40 of 60.
    EXPECT_FLOAT_EQ(light.innerConeDegrees, 40.0F);

    ASSERT_EQ(run.logs.size(), 1U);
    EXPECT_EQ(run.logs[0],
        "velocity:2.0 spin:180 ahead:True wall:5 distance:5.0 normal:-1 missed:True "
        "range:12 angle:60 intensity:3");
}

TEST(CSharpScriptHostPhysicsTests, PhysicsNeedsItsCapability)
{
    TestScriptWorld world;
    const auto run = RunPhysicsScript("saga_csharp_host_physics_denied",
        {kTransformReadWriteCapability, "World.Appearance.ReadWrite",
         "Gameplay.World.FindEntity"},
        world);

    ASSERT_FALSE(run.lastUpdate.Succeeded());
    const auto& diagnostics = run.lastUpdate.diagnostics;
    EXPECT_TRUE(std::any_of(diagnostics.begin(), diagnostics.end(), [](const auto& diagnostic)
    {
        return diagnostic.diagnostic.code.value == ScriptCapabilityDenied &&
            diagnostic.metadata.contains("capability") &&
            diagnostic.metadata.at("capability") == kPhysicsCapability;
    })) << DescribeDiagnostics(diagnostics);
    EXPECT_FLOAT_EQ(world.Velocity(run.self).y, 0.0F);
    EXPECT_TRUE(world.Pushes(run.self).empty());
}
