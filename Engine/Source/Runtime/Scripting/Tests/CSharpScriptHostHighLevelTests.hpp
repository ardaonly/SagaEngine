// SPDX-License-Identifier: MPL-2.0
/// @file CSharpScriptHostHighLevelTests.hpp
/// @brief The high-level C# behavior API reaches the world: transform, look,
///        spawning and destroying, time and repeatable random numbers.

#pragma once

#include <cmath>

namespace
{

[[nodiscard]] std::vector<std::string> HighLevelCapabilities()
{
    return {kTransformReadWriteCapability, "World.Appearance.ReadWrite",
        "Gameplay.World.CreateEntity", "Gameplay.World.DestroyEntity"};
}

/// Runs HighLevelApiScript for @p frames updates on a fresh world and returns its logs.
std::vector<std::string> RunHighLevelScript(const std::filesystem::path& packageRoot,
                                            const int frames, TestScriptWorld& world,
                                            ScriptEntityHandle& self)
{
    std::vector<ScriptLogEvent> logs;
    CSharpScriptHost host(HostOptions(&world, &logs));
    ScriptLifecycleService service(host);
    const auto loadResult = service.LoadPackage(MakePackageRequest(packageRoot));
    EXPECT_TRUE(loadResult.Succeeded()) << DescribeDiagnostics(loadResult.diagnostics);
    self = world.CreateEntity("hero").entity;
    const auto instance = service.CreateInstance(
        MakeInstanceRequest(loadResult.package, "Game.HighLevelApiScript", self));
    EXPECT_TRUE(instance.Succeeded()) << DescribeDiagnostics(instance.diagnostics);
    EXPECT_TRUE(service.StartInstance(instance.instance).Succeeded());
    for (int frame = 0; frame < frames; ++frame)
    {
        const auto update = service.UpdateInstance(instance.instance, 0.016);
        EXPECT_TRUE(update.Succeeded()) << DescribeDiagnostics(update.diagnostics);
    }
    std::vector<std::string> messages;
    for (const auto& log : logs)
        messages.push_back(log.message);
    return messages;
}

} // namespace

TEST(CSharpScriptHostHighLevelTests, BehaviorChangesTransformAndLook)
{
    const auto packageRoot =
        CreateValidPackage("saga_csharp_host_high_level", HighLevelCapabilities());
    TestScriptWorld world;
    ScriptEntityHandle self;
    const auto logs = RunHighLevelScript(packageRoot, 2, world, self);

    const auto position = world.Position(self);
    EXPECT_FLOAT_EQ(position.x, 2.0F);
    EXPECT_FLOAT_EQ(position.y, 4.0F);
    EXPECT_FLOAT_EQ(position.z, 0.0F);

    // Two 45 degree turns around Y: a quarter turn.
    const auto rotation = world.Rotation(self);
    EXPECT_NEAR(rotation.y, std::sin(3.14159265F / 4.0F), 1.0e-4F);
    EXPECT_NEAR(rotation.w, std::cos(3.14159265F / 4.0F), 1.0e-4F);

    const auto scale = world.Scale(self);
    EXPECT_FLOAT_EQ(scale.x, 2.0F);
    EXPECT_FLOAT_EQ(scale.y, 3.0F);
    EXPECT_FLOAT_EQ(scale.z, 4.0F);
    EXPECT_FLOAT_EQ(world.Color(self).r, 1.0F);
    EXPECT_FLOAT_EQ(world.Color(self).g, 0.76F);
    EXPECT_FALSE(world.Visible(self)) << "Visible is set to false on the second frame";

    // Each frame spawned one object and destroyed it again.
    EXPECT_EQ(world.EntityCount(), 1U);

    ASSERT_EQ(logs.size(), 2U);
    EXPECT_EQ(logs[0].rfind("frame:1 elapsed:0.016 yaw:45.0 random:", 0), 0U) << logs[0];
    EXPECT_EQ(logs[1].rfind("frame:2 elapsed:0.032 yaw:90.0 random:", 0), 0U) << logs[1];
}

TEST(CSharpScriptHostHighLevelTests, RandomRepeatsForTheSameBehaviorAndObject)
{
    const auto packageRoot =
        CreateValidPackage("saga_csharp_host_high_level_random", HighLevelCapabilities());
    TestScriptWorld firstWorld;
    TestScriptWorld secondWorld;
    ScriptEntityHandle firstSelf;
    ScriptEntityHandle secondSelf;
    const auto first = RunHighLevelScript(packageRoot, 3, firstWorld, firstSelf);
    const auto second = RunHighLevelScript(packageRoot, 3, secondWorld, secondSelf);
    ASSERT_EQ(firstSelf.value, secondSelf.value);
    EXPECT_EQ(first, second);
    ASSERT_EQ(first.size(), 3U);
    EXPECT_NE(first[0].substr(first[0].find("random:")),
              first[1].substr(first[1].find("random:")));
}
