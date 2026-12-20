// SPDX-License-Identifier: MPL-2.0
#include "SagaEngine/ServerAuthority/ZoneServer.h"

#include <algorithm>

namespace SagaEngine::ServerAuthority
{
void ZoneServer::ForEachListener(const std::function<void(IZoneServerListener*)>& notify)
{
    std::lock_guard dispatch(m_dispatchMutex);
    std::vector<IZoneServerListener*> snapshot;
    {
        std::lock_guard lock(m_listenerMutex);
        snapshot = m_listeners;
    }
    for (auto* listener : snapshot)
    {
        {
            std::lock_guard lock(m_listenerMutex);
            if (std::find(m_listeners.begin(), m_listeners.end(), listener) == m_listeners.end())
                continue;
        }
        notify(listener);
    }
}

void ZoneServer::AddListener(IZoneServerListener* listener)
{
    std::lock_guard<std::mutex> lock(m_listenerMutex);
    if (listener && std::find(m_listeners.begin(), m_listeners.end(), listener) == m_listeners.end())
        m_listeners.push_back(listener);
}

void ZoneServer::RemoveListener(IZoneServerListener* listener)
{
    std::lock_guard dispatch(m_dispatchMutex);
    std::lock_guard<std::mutex> lock(m_listenerMutex);
    m_listeners.erase(
        std::remove(m_listeners.begin(), m_listeners.end(), listener),
        m_listeners.end());
}

void ZoneServer::NotifyServerStarted()
{
    RecordServerStartedLifecycle();
    ForEachListener([&](auto* listener) { listener->OnServerStarted(m_config.zoneId, m_boundPort.load()); });
}

void ZoneServer::NotifyServerStopped()
{
    RecordServerStoppedLifecycle();
    ForEachListener([&](auto* listener) { listener->OnServerStopped(m_config.zoneId); });
}

void ZoneServer::NotifyClientConnected(ClientId clientId)
{
    ForEachListener([&](auto* listener) { listener->OnClientConnected(clientId, m_config.zoneId); });
}

void ZoneServer::NotifyClientDisconnected(ClientId clientId)
{
    ForEachListener([&](auto* listener) { listener->OnClientDisconnected(clientId, m_config.zoneId); });
}

void ZoneServer::NotifyInboundPacketNormalized(
    const ::SagaEngine::Networking::NormalizedServerPacketView& packet)
{
    ForEachListener([&](auto* listener) { listener->OnInboundPacketNormalized(packet); });
}

void ZoneServer::NotifyTickCompleted(uint64_t tick, uint64_t durationUs)
{
    ForEachListener([&](auto* listener) { listener->OnTickCompleted(tick, durationUs); });
}

} // namespace SagaEngine::ServerAuthority
