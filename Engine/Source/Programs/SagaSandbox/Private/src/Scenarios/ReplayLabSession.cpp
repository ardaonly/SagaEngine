// SPDX-License-Identifier: MPL-2.0
#include "SagaSandbox/ReplayLabSession.h"

#include "SagaEngine/ECS/Components/TransformComponent.h"
#include "SagaEngine/ECS/StandardComponents.h"

#include <cmath>
#include <utility>

namespace SagaSandbox
{
using namespace SagaEngine::Replay;
namespace ECS = SagaEngine::ECS;

WorldRecordResult ReplayLabSession::OpenDemo()
{
    ECS::EnsureStandardComponentsRegistered();
    MultiplayerRecording net{"Relay / practice", 60};
    ECS::WorldState world;
    const auto a = world.CreateEntity();
    const auto b = world.CreateEntity();
    world.AddComponent<ECS::TransformComponent>(a);
    world.AddComponent<ECS::TransformComponent>(b);
    NetCheckpoint frame;
    frame.players = {1, 2};
    frame.owners = {{101, {a.id, a.version}, 1}, {102, {b.id, b.version}, 2}};
    // Ten seconds, ten snapshots per second. Traffic can occur between snapshots.
    for (std::uint32_t i = 0; i <= 100; ++i)
    {
        const auto tick = 120 + 6 * i;
        const float angle = static_cast<float>(i) * 0.062831853f;
        const float x = 12.f * std::cos(angle), z = 6.f * std::sin(angle);
        world.GetComponent<ECS::TransformComponent>(a)->transform.position = {x, 0.f, z};
        world.GetComponent<ECS::TransformComponent>(b)->transform.position = {-x, 0.f, -z};
        frame.state = {{101, "Relay", "score", static_cast<std::int32_t>(i / 25)}};
        std::vector<NetEvent> events;
        if (i == 0) events = {{tick, NetEventKind::Joined, 1}, {tick, NetEventKind::Joined, 2}};
        else if (i % 10 == 0)
        {
            events.push_back({tick - 2, NetEventKind::Received, 1, 0, 3, 48, true});
            events.push_back({tick, NetEventKind::Sent, 2, 0, 3, 32, false});
        }
        if (i == 50)
        {
            frame.owners[0].player = 2;
            events.push_back({tick, NetEventKind::OwnerChanged, 2, 101});
        }
        const auto result = net.Capture(tick, world, frame, events);
        if (result != WorldRecordResult::Ok) return result;
    }
    const auto result = Open(std::move(net));
    if (result == WorldRecordResult::Ok) (void)Follow({a.id, a.version});
    return result;
}
} // namespace SagaSandbox
