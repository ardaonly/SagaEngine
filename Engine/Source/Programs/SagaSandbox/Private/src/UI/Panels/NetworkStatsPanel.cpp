// SPDX-License-Identifier: MPL-2.0
/// @file NetworkStatsPanel.cpp

#include "SagaSandbox/UI/Panels/NetworkStatsPanel.h"
#include "SagaSandbox/UI/SwissTechnical.h"
#include <imgui.h>
#include <cstdio>

namespace SagaSandbox
{

void NetworkStatsPanel::Render(float /*dt*/, uint64_t /*tick*/)
{
    ImGui::SetNextWindowSize(ImVec2(340, 510), ImGuiCond_FirstUseEver);
    if (!ImGui::Begin(GetTitle().data(), &m_open))
    {
        ImGui::End();
        return;
    }

    ImGui::SeparatorText("RELIABLE CHANNEL");
    if (m_hasChannel)
    {
        m_rttHistory[m_historyOffset] = m_channel.rttMs;
        m_lossHistory[m_historyOffset] = m_channel.packetLossRate * 100.f;
        m_historyOffset = (m_historyOffset + 1) % kHistorySize;
        if (m_sampleCount < kHistorySize) ++m_sampleCount;
        Swiss::Metric("RTT", "%.2f ms", m_channel.rttMs);
        Swiss::History("##rtt", "ms", m_rttHistory, m_historyOffset, m_sampleCount);
        Swiss::Metric("Jitter", "%.2f ms", m_channel.jitterMs);
        Swiss::Metric("Loss", "%.1f%%", m_channel.packetLossRate * 100.f);
        Swiss::History("##loss", "%", m_lossHistory, m_historyOffset, m_sampleCount);
        Swiss::Metric("Sent", "%llu", static_cast<unsigned long long>(m_channel.packetsSent));
        Swiss::Metric("Received", "%llu", static_cast<unsigned long long>(m_channel.packetsReceived));
        Swiss::Metric("Lost", "%llu", static_cast<unsigned long long>(m_channel.packetsLost));
        Swiss::Metric("Retransmitted", "%llu", static_cast<unsigned long long>(m_channel.packetsRetransmit));
    }
    else ImGui::TextDisabled("No channel samples");
    ImGui::SeparatorText("REPLICATION");
    if (m_hasReplication)
    {
        Swiss::Metric("Clients", "%u", m_replication.connectedClients);
        Swiss::Metric("Entities", "%u", m_replication.entitiesReplicated);
        Swiss::Metric("Dirty components", "%u", m_replication.dirtyComponents);
        Swiss::Metric("Replication", "%.1f Hz", m_replication.replicationHz);
    }
    else ImGui::TextDisabled("No replication samples");
    ImGui::End();
}

} // namespace SagaSandbox
