// SPDX-License-Identifier: MPL-2.0
/// @file CSharpScriptHostTwoDepthsTests.hpp
/// @brief One small game written twice: readable high-level C# (a behavior per
///        coin) and fast low-level C# (one system over a query). Both must
///        play the same, bit for bit; the cost of each is printed.

#pragma once

namespace
{
struct TwoDepthsRun
{
    std::vector<ScriptVector3> positions;
    int collected = 0;
    double microsecondsPerFrame = 0;
};

[[nodiscard]] int CountCollected(const std::vector<ScriptLogEvent>& logs)
{
    int collected = 0;
    for (const auto& log : logs)
    {
        if (log.message == "collected") ++collected;
        else if (log.message.starts_with("collected:")) collected += std::stoi(log.message.substr(10));
    }
    return collected;
}

/// Runs the coin game with @p coins coins for @p frames frames at 60 frames a second.
[[nodiscard]] TwoDepthsRun RunCoinGame(bool lowLevel, int coins, int frames)
{
    TwoDepthsRun run;
    const auto packageRoot = CreateValidPackage(
        lowLevel ? "saga_csharp_host_two_depths_low" : "saga_csharp_host_two_depths_high",
        {kTransformReadWriteCapability, "Gameplay.World.FindEntity"});
    TestScriptWorld world;
    std::vector<ScriptLogEvent> logs;
    CSharpScriptHost host(HostOptions(&world, &logs));
    ScriptLifecycleService service(host);
    const auto loadResult = service.LoadPackage(MakePackageRequest(packageRoot));
    EXPECT_TRUE(loadResult.Succeeded()) << DescribeDiagnostics(loadResult.diagnostics);
    if (!loadResult.Succeeded()) return run;

    std::vector<ScriptInstanceHandle> instances;
    std::vector<ScriptEntityHandle> entities;
    for (int index = 0; index < coins; ++index)
    {
        const auto entity = world.CreateEntity("coin").entity;
        // Coins start at different heights, so they are collected at different times.
        world.SetPosition(entity, {static_cast<float>(index), static_cast<float>(index % 10) * 0.1F, 0.0F});
        const auto instance = service.CreateInstance(MakeInstanceRequest(
            loadResult.package, lowLevel ? "Game.CoinMarker" : "Game.RisingCoin", entity));
        EXPECT_TRUE(instance.Succeeded()) << DescribeDiagnostics(instance.diagnostics);
        // Markers have no update of their own; only the system runs each frame.
        if (!lowLevel) instances.push_back(instance.instance);
        entities.push_back(entity);
    }
    if (lowLevel)
    {
        const auto system = service.CreateInstance(MakeInstanceRequest(
            loadResult.package, "Game.RisingCoinSystem", world.CreateEntity("game").entity));
        EXPECT_TRUE(system.Succeeded()) << DescribeDiagnostics(system.diagnostics);
        instances.push_back(system.instance);
    }

    const auto start = std::chrono::steady_clock::now();
    for (int frame = 0; frame < frames; ++frame)
    {
        const auto update = service.UpdateInstances(instances, 1.0 / 60.0);
        EXPECT_TRUE(update.Succeeded()) << DescribeDiagnostics(update.diagnostics);
        if (!update.Succeeded()) return run;
    }
    const auto elapsed = std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - start);
    run.microsecondsPerFrame = elapsed.count() / frames;
    for (const auto entity : entities) run.positions.push_back(world.Position(entity));
    run.collected = CountCollected(logs);
    return run;
}
} // namespace

TEST(CSharpScriptHostTwoDepthsTests, HighAndLowLevelPlayTheSameGame)
{
    constexpr int Coins = 200;
    constexpr int Frames = 240;
    const auto high = RunCoinGame(false, Coins, Frames);
    const auto low = RunCoinGame(true, Coins, Frames);
    ASSERT_EQ(high.positions.size(), static_cast<std::size_t>(Coins));
    ASSERT_EQ(low.positions.size(), static_cast<std::size_t>(Coins));
    for (int index = 0; index < Coins; ++index)
    {
        EXPECT_EQ(high.positions[index].x, low.positions[index].x) << "coin " << index;
        EXPECT_EQ(high.positions[index].y, low.positions[index].y) << "coin " << index;
        EXPECT_EQ(high.positions[index].z, low.positions[index].z) << "coin " << index;
    }
    EXPECT_GT(high.collected, Coins) << "every coin is collected at least once in four seconds";
    EXPECT_EQ(high.collected, low.collected);
    std::printf("[two depths] %d coins: high level %.1f us/frame, low level %.1f us/frame\n",
        Coins, high.microsecondsPerFrame, low.microsecondsPerFrame);
}
