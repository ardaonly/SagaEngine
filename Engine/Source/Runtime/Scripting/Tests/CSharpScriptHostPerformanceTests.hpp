// SPDX-License-Identifier: MPL-2.0
/// @file CSharpScriptHostPerformanceTests.hpp
/// @brief Per-frame cost of the C# script API: managed allocations and update throughput.

#pragma once

#include <chrono>
#include <cstdio>
#include <map>

namespace
{

class PerformanceStatePort final : public SagaEngine::Scripting::ISagaScriptStatePort
{
public:
    SagaEngine::Scripting::ScriptStateBoolResult GetBool(const std::string& key) const override
    {
        SagaEngine::Scripting::ScriptStateBoolResult result;
        result.succeeded = true;
        const auto iterator = bools_.find(key);
        result.value = iterator != bools_.end() && iterator->second;
        return result;
    }
    SagaEngine::Scripting::ScriptStateInt32Result AddInt32(
        const std::string& key, const std::int32_t delta) override
    {
        SagaEngine::Scripting::ScriptStateInt32Result result;
        result.succeeded = true;
        result.value = ints_[key] += delta;
        return result;
    }
    ScriptHostOperationResult SetBool(const std::string& key, const bool value) override
    {
        bools_[key] = value;
        return Succeeded();
    }
    ScriptHostOperationResult SetString(const std::string&, const std::string&) override
    {
        return Succeeded();
    }
    SagaEngine::Scripting::ScriptStateInt32Result GetInt32(const std::string& key) const override
    {
        SagaEngine::Scripting::ScriptStateInt32Result result;
        result.succeeded = true;
        const auto iterator = ints_.find(key);
        result.value = iterator == ints_.end() ? 0 : iterator->second;
        return result;
    }
    SagaEngine::Scripting::ScriptStateDoubleResult GetDouble(const std::string& key) const override
    {
        SagaEngine::Scripting::ScriptStateDoubleResult result;
        result.succeeded = true;
        const auto iterator = doubles_.find(key);
        result.value = iterator == doubles_.end() ? 0.0 : iterator->second;
        return result;
    }
    ScriptHostOperationResult SetInt32(const std::string& key, const std::int32_t value) override
    {
        ints_[key] = value;
        return Succeeded();
    }
    ScriptHostOperationResult SetDouble(const std::string& key, const double value) override
    {
        doubles_[key] = value;
        return Succeeded();
    }

private:
    static ScriptHostOperationResult Succeeded()
    {
        ScriptHostOperationResult result;
        result.succeeded = true;
        return result;
    }

    std::map<std::string, bool, std::less<>> bools_;
    std::map<std::string, std::int32_t, std::less<>> ints_;
    std::map<std::string, double, std::less<>> doubles_;
};

class PerformanceInputPort final : public SagaEngine::Scripting::ISagaScriptInputPort
{
public:
    SagaEngine::Scripting::ScriptStateBoolResult Query(
        const SagaEngine::Scripting::ScriptStateContext&, const std::string&,
        SagaEngine::Scripting::ScriptLogicalInputState) const override
    {
        SagaEngine::Scripting::ScriptStateBoolResult result;
        result.succeeded = true;
        return result;
    }
    SagaEngine::Scripting::ScriptStateDoubleResult GetValue(
        const SagaEngine::Scripting::ScriptStateContext&, const std::string&) const override
    {
        SagaEngine::Scripting::ScriptStateDoubleResult result;
        result.succeeded = true;
        result.value = 0.5;
        return result;
    }
};

[[nodiscard]] std::vector<std::string> PerformanceCapabilities()
{
    return {kTransformReadWriteCapability, "Gameplay.State.ReadWrite",
        "Gameplay.Input.Read", "Gameplay.Configuration.Read", "World.Appearance.ReadWrite",
        "Gameplay.World.FindEntity"};
}

} // namespace

/// Runs one update of @p className with every port wired and returns its log lines.
inline std::vector<std::string> RunProbeScript(const char* className)
{
    // One package folder per probe: a loaded package keeps its folder locked.
    const auto packageName = std::string("saga_csharp_host_probe_") + className;
    const auto packageRoot = CreateValidPackage(packageName.c_str(), PerformanceCapabilities());
    TestScriptWorld world;
    PerformanceStatePort state;
    PerformanceInputPort input;
    const auto self = world.CreateEntity("probe").entity;
    std::vector<ScriptLogEvent> logs;

    auto options = HostOptions(&world, &logs);
    options.statePort = &state;
    options.inputPort = &input;
    CSharpScriptHost host(std::move(options));
    ScriptLifecycleService service(host);

    const auto loadResult = service.LoadPackage(MakePackageRequest(packageRoot));
    EXPECT_TRUE(loadResult.Succeeded()) << DescribeDiagnostics(loadResult.diagnostics);
    auto request = MakeInstanceRequest(loadResult.package, className, self);
    request.instanceConfigurationCanonicalJson = R"({"speed":4})";
    const auto instance = service.CreateInstance(request);
    EXPECT_TRUE(instance.Succeeded()) << DescribeDiagnostics(instance.diagnostics);
    EXPECT_TRUE(service.StartInstance(instance.instance).Succeeded());
    const auto update = service.UpdateInstance(instance.instance, 0.016);
    EXPECT_TRUE(update.Succeeded()) << DescribeDiagnostics(update.diagnostics);

    std::vector<std::string> messages;
    for (const auto& log : logs)
        messages.push_back(log.message);
    return messages;
}

TEST(CSharpScriptHostPerformanceTests, TypicalFrameApiAllocatesNoManagedMemory)
{
    const auto logs = RunProbeScript("Game.AllocationProbeScript");
    ASSERT_FALSE(logs.empty());
    std::string allLogs;
    for (const auto& log : logs)
        allLogs += log + "\n";
    // The breakdown lines after the total name the call that allocates.
    EXPECT_EQ(logs.front(), "Allocated:0") << allLogs;
}

TEST(CSharpScriptHostPerformanceTests, ReportsCostPerApiCall)
{
    const auto logs = RunProbeScript("Game.CallCostProbeScript");
    ASSERT_EQ(logs.size(), 7U);
    for (const auto& log : logs)
    {
        EXPECT_EQ(log.rfind("Cost:", 0), 0U) << log;
        std::printf("[ PERF     ] %s ns per call\n", log.substr(5).c_str());
    }
}

/// Runs @p className on many entities and returns nanoseconds per behavior update.
/// @p batched picks the one-call-per-frame path; otherwise each instance is
/// updated through its own lifecycle call, the path used before batching.
/// Cost of one frame divided by the number of moved objects. With
/// @p systemClass, one extra instance of that system runs after the behaviors,
/// as a game that moves its objects from a system would.
inline double MeasureUpdateCost(const std::string& className, const bool batched,
                                float* firstEntityX = nullptr,
                                const char* systemClass = nullptr)
{
    constexpr int kBehaviors = 1000;
    constexpr int kWarmupFrames = 10;
    constexpr int kFrames = 100;
    // One package folder per run: a loaded package keeps its folder locked.
    const auto packageName = std::string("saga_csharp_host_benchmark_") + className +
                             (systemClass != nullptr ? "_system" : "") +
                             (batched ? "_batched" : "_each");
    const auto packageRoot = CreateValidPackage(
        packageName.c_str(), {kTransformReadWriteCapability, "Gameplay.World.FindEntity"});
    TestScriptWorld world;
    CSharpScriptHost host(HostOptions(&world));
    ScriptLifecycleService service(host);
    const auto loadResult = service.LoadPackage(MakePackageRequest(packageRoot));
    EXPECT_TRUE(loadResult.Succeeded()) << DescribeDiagnostics(loadResult.diagnostics);

    std::vector<ScriptInstanceHandle> instances;
    std::vector<ScriptEntityHandle> entities;
    for (int index = 0; index < kBehaviors; ++index)
    {
        const auto entity = world.CreateEntity("mover").entity;
        const auto instance = service.CreateInstance(
            MakeInstanceRequest(loadResult.package, className.c_str(), entity));
        EXPECT_TRUE(instance.Succeeded()) << DescribeDiagnostics(instance.diagnostics);
        EXPECT_TRUE(service.StartInstance(instance.instance).Succeeded());
        instances.push_back(instance.instance);
        entities.push_back(entity);
    }
    if (systemClass != nullptr)
    {
        const auto system = service.CreateInstance(MakeInstanceRequest(
            loadResult.package, systemClass, world.CreateEntity("game").entity));
        EXPECT_TRUE(system.Succeeded()) << DescribeDiagnostics(system.diagnostics);
        instances.push_back(system.instance);
    }

    const auto runFrames = [&](const int count)
    {
        for (int frame = 0; frame < count; ++frame)
        {
            if (batched)
            {
                const auto result = service.UpdateInstances(instances, 0.01);
                if (!result.Succeeded())
                    return DescribeDiagnostics(result.diagnostics);
                continue;
            }
            for (const auto instance : instances)
            {
                const auto result = service.UpdateInstance(instance, 0.01);
                if (!result.Succeeded())
                    return DescribeDiagnostics(result.diagnostics);
            }
        }
        return std::string{};
    };
    // Warm up for wall time, not frame count: tiered JIT swaps in optimized code
    // only after a delay, and the steady state is what a running game sees.
    const auto warmupStart = std::chrono::steady_clock::now();
    while (std::chrono::steady_clock::now() - warmupStart < std::chrono::milliseconds(600))
        EXPECT_EQ(runFrames(kWarmupFrames), "");
    // Best of several rounds: the scheduler can move the thread between fast
    // and efficient cores, and the fastest round is the repeatable number.
    constexpr int kRounds = 5;
    double perBehavior = 0.0;
    for (int round = 0; round < kRounds; ++round)
    {
        const auto start = std::chrono::steady_clock::now();
        EXPECT_EQ(runFrames(kFrames), "");
        const auto elapsed = std::chrono::steady_clock::now() - start;
        const auto nanoseconds =
            std::chrono::duration_cast<std::chrono::nanoseconds>(elapsed).count();
        const double roundCost = static_cast<double>(nanoseconds) / (kBehaviors * kFrames);
        if (round == 0 || roundCost < perBehavior)
            perBehavior = roundCost;
    }

    if (firstEntityX != nullptr)
        *firstEntityX = world.Position(entities.front()).x;
    std::printf("[ PERF     ] %s%s%s, %s: %.1f ns per object (%d objects, %.3f ms per frame)\n",
        className.c_str(), systemClass != nullptr ? " + " : "",
        systemClass != nullptr ? systemClass : "", batched ? "batched" : "one call each",
        perBehavior, kBehaviors, perBehavior * kBehaviors / 1.0e6);
    return perBehavior;
}

TEST(CSharpScriptHostPerformanceTests, ReportsUpdateCostPerBehavior)
{
    float moverX = 0.0F;
    const double batchedMover = MeasureUpdateCost("Game.MoverBenchmarkScript", true, &moverX);
    EXPECT_GT(moverX, 0.01F * 210);
    const double perCallMover = MeasureUpdateCost("Game.MoverBenchmarkScript", false);
    const double batchedEmpty = MeasureUpdateCost("Game.EmptyBenchmarkScript", true);
    EXPECT_GT(batchedMover, 0.0);
    EXPECT_GT(perCallMover, 0.0);
    EXPECT_GT(batchedEmpty, 0.0);
}

TEST(CSharpScriptHostPerformanceTests, ComparesHighLevelAndLowLevelMovers)
{
    float highX = 0.0F;
    float lowX = 0.0F;
    const double highLevel =
        MeasureUpdateCost("Game.HighLevelMoverBenchmarkScript", true, &highX);
    const double lowLevel = MeasureUpdateCost(
        "Game.QueryTargetBehavior", true, &lowX, "Game.QueryMoverBenchmarkSystem");
    EXPECT_GT(highX, 0.01F * 210);
    EXPECT_GT(lowX, 0.01F * 210) << "the system moves every object each frame";
    std::printf("[ PERF     ] low level is %.1fx the speed of high level per object\n",
        highLevel / lowLevel);
}
