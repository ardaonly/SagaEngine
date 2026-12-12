// SPDX-License-Identifier: MPL-2.0
/// @file DeterministicSimulationTests.cpp
/// @brief The authoritative simulation gives the same result every time.
///
/// Sixteen actors are driven for 2,400 ticks by a fixed input script. Input
/// values come from an integer generator, not from <random> distributions or
/// <cmath>, so they are bit-identical on every compiler and platform; any
/// difference in the result therefore comes from the engine.
///
/// After every tick the test hashes each actor's exact position bits and the
/// server's decision for every command. The tests compare those hashes
/// between runs in one process. When SAGA_DETERMINISM_TRACE_DIR is set they
/// also write the per-tick hashes there, and the weekly CI run compares the
/// Windows and Linux files (Tools/Developer/CI/compare_determinism_traces.py),
/// because two platforms that disagree would make players desync.

#include "SagaEngine/ServerAuthority/Simulation/AuthoritativeMovementCore.h"

#include "SagaEngine/Input/Commands/InputCommandSerializer.h"
#include "SagaEngine/Input/Networking/ClientPrediction.h"
#include "SagaEngine/Simulation/FixedMotion.h"
#include <gtest/gtest.h>

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <string>
#include <vector>

namespace
{

using namespace SagaEngine::ServerAuthority::Simulation;

constexpr std::uint32_t kActors = 16;
constexpr std::uint32_t kTicks = 2400;

/// xorshift32: the same sequence everywhere, unlike std distributions.
struct ScriptRng
{
    std::uint32_t state;
    std::uint32_t Next()
    {
        state ^= state << 13;
        state ^= state >> 17;
        state ^= state << 5;
        return state;
    }
    /// A value in [-limit, limit] with three decimals, exactly representable
    /// as the same float everywhere.
    float Axis(float limit)
    {
        const auto step = static_cast<std::int32_t>(Next() % 2001u) - 1000;
        return static_cast<float>(step) * limit / 1000.0f;
    }
};

struct Fnv
{
    std::uint64_t value = 1469598103934665603ull;
    void Bytes(const void* data, std::size_t size)
    {
        const auto* bytes = static_cast<const std::uint8_t*>(data);
        for (std::size_t i = 0; i < size; ++i)
        {
            value ^= bytes[i];
            value *= 1099511628211ull;
        }
    }
    template <typename T> void Add(const T& v) { Bytes(&v, sizeof(v)); }
    void AddFloat(float f)
    {
        std::uint32_t bits = 0;
        std::memcpy(&bits, &f, sizeof(bits));
        Add(bits);
    }
};

AuthoritativeMovementCoreConfig ScenarioConfig()
{
    AuthoritativeMovementCoreConfig config;
    config.movementUnitsPerSecond = 9.0f;
    config.maxInputMagnitude = 1.2f;   // some scripted inputs are over this
    config.maxCommandsPerClientPerTick = 4;
    config.inputQueue.capacity = 64;
    config.movementValidator.maxHorizontalSpeed = 8.0f; // fast moves get clamped
    config.movementValidator.maxVerticalSpeed = 6.0f;
    config.movementValidator.maxAcceleration = 400.0f;
    config.movementValidator.teleportDistance = 4.0f;
    return config;
}

/// Clients are visited in this order when their input is handed to the
/// server. Network arrival order varies; the result must not.
enum class ArrivalOrder
{
    Ascending,
    Shuffled,
};

std::vector<std::uint64_t> RunScenario(std::uint32_t seed, ArrivalOrder order)
{
    AuthoritativeMovementCore core(ScenarioConfig());
    for (std::uint32_t i = 0; i < kActors; ++i)
    {
        const Vector3 start{static_cast<float>(i) * 3.0f, 0.0f, static_cast<float>(i % 4) * -2.5f};
        EXPECT_TRUE(core.RegisterActor(ClientId{i + 1}, EntityId{1000 + i}, start));
    }

    // One generator per client, so arrival order cannot change what a client sends.
    std::vector<ScriptRng> scripts;
    for (std::uint32_t i = 0; i < kActors; ++i)
        scripts.push_back(ScriptRng{seed * 7919u + i * 104729u + 1u});
    ScriptRng shuffle{seed ^ 0x9e3779b9u};
    std::vector<std::uint64_t> nextSequence(kActors, 1);

    constexpr float kDts[] = {1.0f / 60.0f, 1.0f / 30.0f, 1.0f / 120.0f, 1.0f / 60.0f};
    std::vector<std::uint64_t> trace;
    trace.reserve(kTicks);
    for (std::uint64_t tick = 1; tick <= kTicks; ++tick)
    {
        std::vector<std::uint32_t> clients(kActors);
        for (std::uint32_t i = 0; i < kActors; ++i)
            clients[i] = i;
        if (order == ArrivalOrder::Shuffled)
            for (std::uint32_t i = kActors - 1; i > 0; --i)
                std::swap(clients[i], clients[shuffle.Next() % (i + 1)]);

        for (const auto i : clients)
        {
            auto& script = scripts[i];
            // Usually one command, sometimes none (a dropped frame), sometimes a burst.
            const auto roll = script.Next() % 10u;
            const std::uint32_t commands = roll == 0 ? 0u : roll < 8 ? 1u : 3u;
            for (std::uint32_t c = 0; c < commands; ++c)
            {
                InputCommand command;
                command.sequence = nextSequence[i]++;
                command.clientTick = tick;
                command.serverRecvTick = tick;
                command.moveX = script.Axis(1.5f);
                command.moveY = (script.Next() % 8u == 0) ? script.Axis(1.0f) : 0.0f;
                command.moveZ = script.Axis(1.5f);
                command.lookYaw = script.Axis(3.0f);
                command.buttonMask = script.Next() & 0xffu;
                (void)core.EnqueueInput(ClientId{i + 1}, EntityId{1000 + i}, command);
            }
        }

        const auto report = core.Tick(tick, kDts[tick % 4]);
        Fnv hash;
        hash.Add(tick);
        for (const auto& result : report.results)
        {
            hash.Add(result.entityId);
            hash.Add(result.inputSequence);
            hash.Add(static_cast<std::uint8_t>(result.decision));
        }
        for (std::uint32_t i = 0; i < kActors; ++i)
        {
            const auto position = core.GetActorPosition(EntityId{1000 + i});
            EXPECT_TRUE(position.has_value());
            hash.AddFloat(position->x);
            hash.AddFloat(position->y);
            hash.AddFloat(position->z);
        }
        trace.push_back(hash.value);
    }
    return trace;
}

void WriteTrace(const std::string& name, const std::vector<std::uint64_t>& trace)
{
    const char* dir = std::getenv("SAGA_DETERMINISM_TRACE_DIR");
    if (dir == nullptr || *dir == '\0')
        return;
    std::filesystem::create_directories(dir);
    std::ofstream out(std::filesystem::path(dir) / (name + ".trace"), std::ios::binary);
    out << "# Saga determinism trace: " << name << "\n";
    char line[64];
    for (std::size_t i = 0; i < trace.size(); ++i)
    {
        std::snprintf(line, sizeof(line), "%zu %016llx\n", i + 1,
                      static_cast<unsigned long long>(trace[i]));
        out << line;
    }
}

std::size_t FirstDifference(const std::vector<std::uint64_t>& a, const std::vector<std::uint64_t>& b)
{
    const auto mismatch = std::mismatch(a.begin(), a.end(), b.begin(), b.end());
    return static_cast<std::size_t>(mismatch.first - a.begin()) + 1;
}

} // namespace

TEST(DeterministicSimulationTests, SameInputsGiveTheSameResultEveryTick)
{
    const auto first = RunScenario(1, ArrivalOrder::Ascending);
    const auto second = RunScenario(1, ArrivalOrder::Ascending);
    ASSERT_EQ(first.size(), kTicks);
    EXPECT_EQ(first, second) << "first difference at tick " << FirstDifference(first, second);
    WriteTrace("authoritative-movement", first);
}

TEST(DeterministicSimulationTests, InputArrivalOrderDoesNotChangeTheResult)
{
    const auto ordered = RunScenario(2, ArrivalOrder::Ascending);
    const auto shuffled = RunScenario(2, ArrivalOrder::Shuffled);
    EXPECT_EQ(ordered, shuffled) << "first difference at tick " << FirstDifference(ordered, shuffled);
}

TEST(DeterministicSimulationTests, DifferentInputsGiveDifferentResults)
{
    // Guards the test itself: a hash that ignored the world would always match.
    const auto a = RunScenario(3, ArrivalOrder::Ascending);
    const auto b = RunScenario(4, ArrivalOrder::Ascending);
    EXPECT_NE(a.back(), b.back());
}

TEST(DeterministicSimulationTests, FixedMotionWireReplayAndPrediction)
{
    namespace Input = SagaEngine::Input;
    using SagaEngine::Simulation::FixedMotion;
    using Codec = Input::InputCommandSerializer;
    const auto step = [](FixedMotion state, const Input::InputCommand& cmd) {
        // X/Y input maps to the X/Z plane, as in AuthoritativeMovementInputAdapter.
        EXPECT_TRUE(state.Step({cmd.moveX, 0, cmd.moveY}, 475136, 60)); // 7.25 m/s
        return state;
    };
    Input::ClientPrediction<FixedMotion> client({step, std::equal_to<FixedMotion>{}});
    ScriptRng rng{0x714be037u};
    const auto axis = [&] { return static_cast<std::int32_t>(rng.Next() % 131073u) - 65536; };
    FixedMotion server{}, checkpoint{};
    std::vector<Input::InputCommand> pending;
    std::vector<std::uint64_t> trace;
    for (std::uint32_t tick = 1; tick <= kTicks; ++tick)
    {
        auto cmd = Input::MakeInputCommand(tick, tick, 0);
        cmd.moveX = axis();
        cmd.moveY = axis();
        Input::InputCommand decoded{};
        ASSERT_EQ(Codec::Deserialize(Codec::Serialize(cmd), decoded), Codec::DeserializeResult::Ok);
        server = step(server, decoded);
        if (tick == 2200) checkpoint = server;
        if (tick > 2200) pending.push_back(cmd);
        if (tick == 2200) cmd.moveX = 2 * Input::kFixedScale; // Deliberate prediction mismatch.
        client.ApplyLocalCommand(cmd, client.GetPredictedState());
        if (tick < 2200) ASSERT_EQ(client.GetPredictedState(), server);

        Fnv hash;
        const auto add = [&](std::uint64_t word) {
            for (int i = 0; i < 8; ++i) hash.Add(static_cast<std::uint8_t>(word >> (8*i)));
        };
        add(tick);
        add(server.position.x.raw);
        add(server.position.y.raw);
        add(server.position.z.raw);
        for (const auto carry : server.remainder) add(carry);
        add(server.tickRate);
        trace.push_back(hash.value);
    }

    ASSERT_NE(client.GetPredictedState(), server);
    const auto correction = client.Reconcile(2200, checkpoint, pending);
    ASSERT_TRUE(correction.corrected);
    EXPECT_EQ(correction.correctedState, server);
    EXPECT_EQ(client.GetPredictedState(), server);
    // Independent integer reference, including per-axis division remainders.
    EXPECT_EQ(trace.front(), 0x6dc04a108a310a56ULL);
    EXPECT_EQ(trace[59], 0xdc79be4c19a2b236ULL);
    EXPECT_EQ(trace[599], 0x133751fff859f45dULL);
    EXPECT_EQ(trace.back(), 0x38385827985f7e1dULL);
    WriteTrace("fixed-motion", trace);
}
