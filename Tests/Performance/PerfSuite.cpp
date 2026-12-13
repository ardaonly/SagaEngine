// SPDX-License-Identifier: MPL-2.0
//
// A fixed set of engine hot paths, timed the same way every week so a
// slowdown shows up as a number that changed. Each measurement is the median
// of several samples, in nanoseconds per item, written as JSON:
//
//   SagaPerfSuite --out perf.json [--samples 15] [--scale 1.0]
//
// Tools/Developer/CI/perf_history.py compares two such files. Keep metric
// names stable: renaming one starts its history over.

#include "SagaEngine/ECS/ComponentRegistry.h"
#include "SagaEngine/ECS/WorldState.h"
#include "SagaEngine/Networking/Packet.h"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace
{
using Clock = std::chrono::steady_clock;
using SagaEngine::ECS::EntityHandle;
using SagaEngine::ECS::WorldState;

struct PerfPosition { float x, y, z; };
struct PerfVelocity { float x, y, z; };
struct PerfHealth { int value; };

void RegisterComponents()
{
    auto& registry = SagaEngine::ECS::ComponentRegistry::Instance();
    if (!registry.IsRegistered<PerfPosition>()) registry.Register<PerfPosition>(0x7E500001, "PerfPosition");
    if (!registry.IsRegistered<PerfVelocity>()) registry.Register<PerfVelocity>(0x7E500002, "PerfVelocity");
    if (!registry.IsRegistered<PerfHealth>()) registry.Register<PerfHealth>(0x7E500003, "PerfHealth");
}

/// Keeps results alive so the optimizer cannot drop the measured work.
volatile std::uint64_t g_sink = 0;

/// Median nanoseconds per item over `samples` runs of `body`, which handles
/// `items` items. `setup` runs untimed before every sample.
double Measure(int samples, std::size_t items, const std::function<void()>& setup,
               const std::function<void()>& body)
{
    std::vector<double> perItem;
    setup();
    body(); // warm-up
    for (int i = 0; i < samples; ++i)
    {
        setup();
        const auto start = Clock::now();
        body();
        const auto elapsed = std::chrono::duration<double, std::nano>(Clock::now() - start).count();
        perItem.push_back(elapsed / double(items));
    }
    std::sort(perItem.begin(), perItem.end());
    return perItem[perItem.size() / 2];
}

WorldState MakeWorld(std::size_t entities)
{
    WorldState world;
    for (std::size_t i = 0; i < entities; ++i)
    {
        const auto entity = world.CreateEntity();
        world.AddComponent<PerfPosition>(entity, {float(i), 0, 0});
        if (i % 2 == 0) world.AddComponent<PerfVelocity>(entity, {1, 0, 0});
        if (i % 3 == 0) world.AddComponent<PerfHealth>(entity, {100});
    }
    return world;
}
} // namespace

int main(int argc, char** argv)
{
    std::string out = "perf.json";
    int samples = 15;
    double scale = 1.0;
    for (int i = 1; i < argc; ++i)
    {
        const std::string_view arg = argv[i];
        if (arg == "--out" && i + 1 < argc) out = argv[++i];
        else if (arg == "--samples" && i + 1 < argc) samples = std::max(1, std::atoi(argv[++i]));
        else if (arg == "--scale" && i + 1 < argc) scale = std::atof(argv[++i]);
        else { std::fprintf(stderr, "usage: SagaPerfSuite [--out file] [--samples n] [--scale f]\n"); return 2; }
    }
    RegisterComponents();
    const auto entities = std::max<std::size_t>(16, std::size_t(20000 * scale));
    std::map<std::string, double> metrics;

    // ECS: building a world, querying it, touching every match, saving and loading it.
    std::optional<WorldState> world;
    metrics["ecs.create_entity_with_components"] = Measure(samples, entities,
        [&] { world.reset(); }, [&] { world.emplace(MakeWorld(entities)); });
    world.emplace(MakeWorld(entities));
    metrics["ecs.query_two_components"] = Measure(samples, entities, [] {}, [&] {
        g_sink = g_sink + world->Query<PerfPosition, PerfVelocity>().size();
    });
    const auto moving = world->Query<PerfPosition, PerfVelocity>();
    metrics["ecs.update_matched_entities"] = Measure(samples, moving.size(), [] {}, [&] {
        for (const auto& entity : moving)
        {
            auto* position = world->GetComponent<PerfPosition>(entity);
            const auto* velocity = world->GetComponent<PerfVelocity>(entity);
            position->x += velocity->x;
        }
        g_sink = g_sink + std::uint64_t(world->GetComponent<PerfPosition>(moving.front())->x);
    });
    std::vector<std::uint8_t> saved;
    metrics["ecs.serialize_world"] = Measure(samples, entities, [] {}, [&] {
        saved = world->Serialize();
        g_sink = g_sink + saved.size();
    });
    metrics["ecs.deserialize_world"] = Measure(samples, entities, [] {}, [&] {
        const auto copy = WorldState::Deserialize(saved);
        g_sink = g_sink + copy.Query<PerfPosition>().size();
    });

    // Networking: writing a packet, framing it and reading it back.
    const auto packets = std::max<std::size_t>(16, std::size_t(50000 * scale));
    metrics["net.packet_roundtrip"] = Measure(samples, packets, [] {}, [&] {
        for (std::size_t i = 0; i < packets; ++i)
        {
            SagaEngine::Networking::Packet packet(SagaEngine::Networking::PacketType::KeepAlive);
            packet.SetSequence(std::uint32_t(i));
            for (std::uint32_t field = 0; field < 16; ++field) packet.Write(field * 3u + std::uint32_t(i));
            const auto bytes = packet.GetSerializedData();
            SagaEngine::Networking::Packet decoded;
            if (SagaEngine::Networking::Packet::Deserialize(bytes.data(), bytes.size(), decoded))
                g_sink = g_sink + bytes.size();
        }
    });

    std::ofstream file(out, std::ios::binary | std::ios::trunc);
    file << "{\n  \"schemaVersion\": 1,\n  \"unit\": \"ns per item\",\n  \"metrics\": {";
    bool first = true;
    for (const auto& [name, value] : metrics)
    {
        file << (first ? "\n" : ",\n") << "    \"" << name << "\": " << value;
        std::printf("%-40s %12.2f ns\n", name.c_str(), value);
        first = false;
    }
    file << "\n  }\n}\n";
    return file ? 0 : 1;
}
