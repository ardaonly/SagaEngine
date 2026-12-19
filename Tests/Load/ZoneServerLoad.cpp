// SPDX-License-Identifier: MPL-2.0
//
// Many players on one zone server for a long stretch of game time. Every bot
// sends one movement command per tick, wandering in its own pattern, through
// the same packet path real clients use; the server validates and applies
// them each tick. The run reports how long ticks take, how memory moves and
// how many commands were refused, and fails when:
//
//   - the slowest 1% of ticks take longer than one tick of real time,
//   - memory keeps growing after warm-up (a leak), or
//   - the server refuses or loses commands from well-behaved bots.
//
//   SagaZoneServerLoad --bots 100 --minutes 10 --out load.json
//
// Game time runs as fast as the machine allows, so 10 minutes of play take
// much less on the clock.

#include "SagaEngine/Input/Networking/InputCommandStream.h"
#include "SagaEngine/Input/Replay/InputReplay.h"
#include "SagaEngine/ServerAuthority/ZoneServer.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <string>
#include <string_view>
#include <vector>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <psapi.h>
#if defined(_MSC_VER)
#pragma comment(lib, "psapi.lib")
#endif
#else
#include <unistd.h>
#endif

namespace
{
namespace Net = SagaEngine::Networking;
namespace Sim = SagaEngine::ServerAuthority::Simulation;
using SagaEngine::Input::FixedFromFloat;
using SagaEngine::Input::MakeInputCommand;
using SagaEngine::Input::ZoneInputFrames;
using Clock = std::chrono::steady_clock;

double ResidentMegabytes()
{
#if defined(_WIN32)
    PROCESS_MEMORY_COUNTERS counters{};
    if (GetProcessMemoryInfo(GetCurrentProcess(), &counters, sizeof(counters)))
        return double(counters.WorkingSetSize) / (1024.0 * 1024.0);
    return 0.0;
#else
    std::ifstream statm("/proc/self/statm");
    long pages = 0, resident = 0;
    statm >> pages >> resident;
    return double(resident) * double(sysconf(_SC_PAGESIZE)) / (1024.0 * 1024.0);
#endif
}

// The frame a connected client sends: the command plus the generation the
// server gave its actor. The server drops commands without the right one.
ZoneInputFrames::BoundCommand MovementFrame(std::uint32_t sequence, std::uint32_t tick, float moveX,
                                            float moveY, std::uint64_t generation)
{
    auto command = MakeInputCommand(sequence, tick, 1234);
    command.moveX = FixedFromFloat(moveX);
    command.moveY = FixedFromFloat(moveY);
    return ZoneInputFrames::EncodeBound(command, generation);
}

double Percentile(std::vector<double> values, double fraction)
{
    if (values.empty()) return 0.0;
    std::sort(values.begin(), values.end());
    return values[std::min(values.size() - 1, std::size_t(fraction * double(values.size())))];
}
} // namespace

int main(int argc, char** argv)
{
    int bots = 100;
    double minutes = 10.0;
    std::uint32_t tickRate = 64;
    double maxGrowthMb = 32.0;
    std::string out = "load.json";
    for (int i = 1; i < argc; ++i)
    {
        const std::string_view arg = argv[i];
        if (arg == "--bots" && i + 1 < argc) bots = std::max(1, std::atoi(argv[++i]));
        else if (arg == "--minutes" && i + 1 < argc) minutes = std::atof(argv[++i]);
        else if (arg == "--max-growth-mb" && i + 1 < argc) maxGrowthMb = std::atof(argv[++i]);
        else if (arg == "--out" && i + 1 < argc) out = argv[++i];
        else
        {
            std::fprintf(stderr, "usage: SagaZoneServerLoad [--bots n] [--minutes m] "
                                 "[--max-growth-mb mb] [--out file]\n");
            return 2;
        }
    }

    SagaEngine::ServerAuthority::ZoneServerConfig config;
    config.port = 0;
    config.zoneName = "load-test";
    config.tickRateHz = tickRate;
    config.maxClients = std::uint32_t(bots) + 1;
    SagaEngine::ServerAuthority::ZoneServer server(config);
    if (!server.Initialize())
    {
        std::fprintf(stderr, "the zone server could not start\n");
        return 1;
    }

    for (int bot = 0; bot < bots; ++bot)
    {
        // Spread the bots on a grid so they do not start inside each other.
        const Sim::Vector3 start{float(bot % 10) * 4.0f, 0.0f, float(bot / 10) * 4.0f};
        if (server.RegisterControlledActor(Net::ClientId(1000 + bot), Sim::EntityId(50000 + bot), start) !=
            Sim::ActorOwnershipResult::Registered)
        {
            std::fprintf(stderr, "bot %d could not join\n", bot);
            return 1;
        }
    }

    const auto ticks = std::max<std::uint64_t>(10, std::uint64_t(minutes * 60.0 * tickRate));
    const auto warmup = ticks / 10;
    const double fixedDelta = 1.0 / double(tickRate);
    std::vector<double> tickMs;
    tickMs.reserve(ticks);
    std::uint64_t sent = 0, accepted = 0, refused = 0, malformed = 0;
    double memoryAfterWarmup = 0.0, peakMemory = 0.0;
    const double memoryAtStart = ResidentMegabytes();
    const auto runStarted = Clock::now();

    for (std::uint64_t tick = 1; tick <= ticks; ++tick)
    {
        const auto started = Clock::now();
        for (int bot = 0; bot < bots; ++bot)
        {
            // Each bot walks a slow circle with its own phase: inputs stay
            // within the allowed magnitude and change every tick.
            const double angle = double(tick) * 0.01 + double(bot) * 0.7;
            // Generations count up from 1 in the order actors are registered.
            const auto frame = MovementFrame(std::uint32_t(tick), std::uint32_t(tick),
                                             float(std::cos(angle) * 0.7), float(std::sin(angle) * 0.7),
                                             std::uint64_t(bot) + 1);
            ++sent;
            if (server.ProcessRawInboundPacketForTesting(Net::ClientId(1000 + bot), frame.data(), frame.size()) !=
                Net::ServerPacketNormalizationStatus::Success)
                ++malformed;
        }
        const auto report = server.TickMovementForTesting(tick, fixedDelta);
        for (const auto& result : report.results)
        {
            if (result.decision == Sim::AuthoritativeMovementDecision::Accepted ||
                result.decision == Sim::AuthoritativeMovementDecision::Clamped)
                ++accepted;
            else
                ++refused;
        }
        // Replication would send these; draining them keeps the queue bounded
        // like a running server does.
        (void)server.ConsumeMovementDirtyReplicationIntentsForTesting();
        // Moves the server clock to this tick. Commands are stamped with it on
        // arrival, and ones too far ahead of it are dropped.
        server.ForceTick(fixedDelta);
        tickMs.push_back(std::chrono::duration<double, std::milli>(Clock::now() - started).count());

        if (tick == warmup) memoryAfterWarmup = ResidentMegabytes();
        if (tick % 256 == 0) peakMemory = std::max(peakMemory, ResidentMegabytes());
    }

    const double memoryAtEnd = ResidentMegabytes();
    peakMemory = std::max(peakMemory, memoryAtEnd);
    const double wallSeconds = std::chrono::duration<double>(Clock::now() - runStarted).count();
    const double budgetMs = 1000.0 / double(tickRate);
    const double p50 = Percentile(tickMs, 0.50), p99 = Percentile(tickMs, 0.99);
    const double maxTick = *std::max_element(tickMs.begin(), tickMs.end());
    const double growth = memoryAtEnd - memoryAfterWarmup;
    const auto lost = sent - accepted - refused - malformed;

    struct Check { const char* name; bool passed; };
    const Check checks[]{
        {"p99 tick time within one tick of real time", p99 <= budgetMs},
        {"memory stops growing after warm-up", growth <= maxGrowthMb},
        {"no command refused", refused == 0 && malformed == 0},
        {"no command lost", lost == 0},
    };
    bool passed = true;
    for (const auto& check : checks) passed = passed && check.passed;

    std::printf("%d bots, %.1f game minutes (%llu ticks) in %.1f s\n", bots, minutes,
                static_cast<unsigned long long>(ticks), wallSeconds);
    std::printf("tick ms: p50 %.3f  p99 %.3f  max %.3f  (budget %.3f)\n", p50, p99, maxTick, budgetMs);
    std::printf("memory MB: start %.1f  after warm-up %.1f  end %.1f  peak %.1f\n",
                memoryAtStart, memoryAfterWarmup, memoryAtEnd, peakMemory);
    std::printf("commands: sent %llu  accepted %llu  refused %llu  malformed %llu  lost %llu\n",
                static_cast<unsigned long long>(sent), static_cast<unsigned long long>(accepted),
                static_cast<unsigned long long>(refused), static_cast<unsigned long long>(malformed),
                static_cast<unsigned long long>(lost));
    for (const auto& check : checks)
        std::printf("[%s] %s\n", check.passed ? "PASS" : "FAIL", check.name);

    std::ofstream file(out, std::ios::binary | std::ios::trunc);
    file << "{\n  \"schemaVersion\": 1,\n  \"passed\": " << (passed ? "true" : "false")
         << ",\n  \"bots\": " << bots << ",\n  \"gameMinutes\": " << minutes
         << ",\n  \"ticks\": " << ticks << ",\n  \"wallSeconds\": " << wallSeconds
         << ",\n  \"tickMs\": {\"p50\": " << p50 << ", \"p99\": " << p99 << ", \"max\": " << maxTick
         << ", \"budget\": " << budgetMs << "}"
         << ",\n  \"memoryMb\": {\"start\": " << memoryAtStart << ", \"afterWarmup\": " << memoryAfterWarmup
         << ", \"end\": " << memoryAtEnd << ", \"peak\": " << peakMemory << "}"
         << ",\n  \"commands\": {\"sent\": " << sent << ", \"accepted\": " << accepted
         << ", \"refused\": " << refused << ", \"malformed\": " << malformed << ", \"lost\": " << lost << "}\n}\n";
    return passed ? 0 : 1;
}
