// SPDX-License-Identifier: MPL-2.0
/// @file ReliableChannel.cpp
/// @brief Selective-repeat ARQ implementation with SACK, fast retransmit, and Karn's Algorithm.

#include "SagaEngine/Networking/ReliableChannel.h"
#include "SagaEngine/Core/Log/Log.h"
#include <algorithm>
#include <cmath>

// ─── Constants ──────────────────────────────────────────────────────────────

namespace SagaEngine::Networking {

constexpr float SMOOTHING_FACTOR = 0.125f;   ///< EWMA alpha for RTT smoothing
constexpr float VARIATION_FACTOR = 0.25f;    ///< EWMA alpha for RTT variance
constexpr size_t MAX_RTT_SAMPLES = 100;      ///< Cap on RTT sample history
 ///< Max processed sequences to retain

// ─── Construction & Lifecycle ───────────────────────────────────────────────

ReliableChannel::ReliableChannel(ConnectionId connectionId)
    : m_ConnectionId(connectionId) {
}

bool ReliableChannel::Initialize(const ReliableChannelConfig& config) {
    std::lock_guard<std::mutex> lock(m_Mutex);
    if (m_IsConnected) {
        LOG_WARN("ReliableChannel", "Channel already initialized");
        return false;
    }
    if (!config.windowSize || config.windowSize >= 0x80000000u ||
        !std::isfinite(config.rttTimeoutMultiplier) || config.rttTimeoutMultiplier < 0) return false;
    m_Config = config;
    m_SendWindow.clear();
    m_ReassemblyBuffer.clear();
    m_ReceivedPackets.clear();
    m_PacketsToSend.clear();
    m_PendingAcks.clear();
    m_Notifications.clear();
    m_RttSamples.clear();
    m_DupAckCounts.clear();
    m_NextSendSequence.store(1, std::memory_order_relaxed);
    m_NextExpectedSequence.store(1, std::memory_order_relaxed);
    m_SmoothedRtt = 0.0f;
    m_RttVariation = 0.0f;
    m_LastRttUpdateTime = 0;
    m_NowMs = 0;
    m_LastAckSent = 0;
    m_PacketsSinceLastAck = 0;
    m_Statistics.Reset();
    LOG_INFO("ReliableChannel", "Initialized for connection %llu (window=%u, maxRetrans=%u)",
        m_ConnectionId, config.windowSize, config.maxRetransmissions);
    return true;
}

void ReliableChannel::Shutdown() {
    std::lock_guard<std::mutex> lock(m_Mutex);
    LOG_INFO("ReliableChannel", "Shutting down (sent=%llu, acked=%llu, lost=%llu, fastRetx=%llu)",
        m_Statistics.packetsSent,
        m_Statistics.packetsAcknowledged,
        m_Statistics.packetsLost,
        m_Statistics.fastRetransmits);
    m_IsConnected = false;
    m_SendWindow.clear();
    m_ReassemblyBuffer.clear();
    m_ReceivedPackets.clear();
    m_PacketsToSend.clear();
    m_PendingAcks.clear();
    m_Notifications.clear();
    m_DupAckCounts.clear();
}

// ─── Send Path ──────────────────────────────────────────────────────────────

bool ReliableChannel::Send(Packet packet) {
    std::lock_guard<std::mutex> lock(m_Mutex);
    if (!m_IsConnected) {
        return false;
    }
    
    // Allow unlimited queuing, but only track window_size as "in flight"
    // The window size limit applies to unacknowledged packets waiting for ACK
    if (m_SendWindow.size() >= m_Config.windowSize ||
        (!m_SendWindow.empty() && m_NextSendSequence.load() -
            m_SendWindow.front().packet.GetSequence() >= m_Config.windowSize)) {
        LOG_WARN("ReliableChannel", "Send window full (%zu/%u)",
            m_SendWindow.size(), m_Config.windowSize);
        return false;
    }
    
    uint32_t sequence = m_NextSendSequence.fetch_add(1, std::memory_order_relaxed);
    packet.SetSequence(sequence);

    PendingPacket pending;
    pending.packet = std::move(packet);
    // Measured on the caller's clock. Before the first Update() this is 0,
    // which CheckRetransmissions() treats as "stamp me on the next tick".
    pending.sendTime = m_NowMs;
    pending.retransmitCount = 0;
    pending.acknowledged = false;
    pending.isRetransmission = false;
    m_SendWindow.push_back(std::move(pending));
    m_Statistics.packetsSent++;
    auto& lastPacket = m_SendWindow.back();
    m_PacketsToSend.push_back(lastPacket.packet);
    return true;
}

// ─── Receive Path ───────────────────────────────────────────────────────────

void ReliableChannel::Receive(const uint8_t* data, size_t size) {
    std::vector<std::function<void()>> notifications;
    {
        std::lock_guard lock(m_Mutex);
        if (!m_IsConnected) return;
        ReceiveLocked(data, size);
        notifications.swap(m_Notifications);
    }
    for (auto& notify : notifications) notify();
}

void ReliableChannel::ReceiveLocked(const uint8_t* data, size_t size) {
    Packet packet;
    if (!Packet::Deserialize(data, size, packet)) {
        LOG_WARN("ReliableChannel", "Failed to deserialize packet");
        return;
    }
    m_Statistics.bytesReceived += size;
    if (packet.GetType() == PacketType::Ack) {
        // ACK payload: cumulative ACK sequence (4 bytes) + SACK bitmask (4 bytes)
        uint32_t ackSequence = 0;
        uint32_t sackBitmask = 0;
        size_t offset = 0;
        if (packet.Read(ackSequence, offset)) {
            packet.Read(sackBitmask, offset); // SACK is optional
            ProcessAck(ackSequence, sackBitmask);
        }
        return;
    }
    if (packet.GetType() == PacketType::Nack) {
        uint32_t nackSequence;
        size_t offset = 0;
        if (packet.Read(nackSequence, offset)) {
            ProcessNack(nackSequence);
        }
        return;
    }
    ProcessPacket(packet);
}

void ReliableChannel::Update(uint32_t currentTimeMs) {
    std::vector<std::function<void()>> notifications;
    {
        std::lock_guard lock(m_Mutex);
        if (!m_IsConnected) return;
        m_NowMs = currentTimeMs;
        CheckRetransmissions(currentTimeMs);
        notifications.swap(m_Notifications);
    }
    for (auto& notify : notifications) notify();
}

std::vector<Packet> ReliableChannel::GetReceivedPackets() {
    std::lock_guard<std::mutex> lock(m_Mutex);
    std::vector<Packet> packets;
    packets.swap(m_ReceivedPackets);
    return packets;
}

std::vector<Packet> ReliableChannel::GetPacketsToSend() {
    std::lock_guard<std::mutex> lock(m_Mutex);
    std::vector<Packet> packets;
    packets.swap(m_PacketsToSend);
    for (const auto& packet : packets) m_Statistics.bytesSent += packet.GetTotalSize();
    return packets;
}

ChannelStatistics ReliableChannel::GetStatistics() const {
    std::lock_guard<std::mutex> lock(m_Mutex);
    return m_Statistics;
}

void ReliableChannel::ResetStatistics() {
    std::lock_guard<std::mutex> lock(m_Mutex);
    m_Statistics.Reset();
}

// ─── Inbound Packet Processing ──────────────────────────────────────────────

void ReliableChannel::ProcessPacket(const Packet& packet) {
    uint32_t sequence = packet.GetSequence();

    if (!IsSequenceValid(sequence)) {
        LOG_DEBUG("ReliableChannel", "Invalid sequence %u", sequence);
        return;
    }

    uint32_t expected = m_NextExpectedSequence.load(std::memory_order_relaxed);
    if (sequence - expected >= 0x80000000u || !m_ReassemblyBuffer.emplace(sequence, packet).second) {
        ++m_Statistics.duplicatesReceived;
        SendAck();
        return;
    }
    if (sequence != expected) {
        SendNack(expected);
        ++m_Statistics.nacksSent;
    }
    for (;;) {
        auto it = m_ReassemblyBuffer.find(expected);
        if (it == m_ReassemblyBuffer.end()) break;
        m_ReceivedPackets.push_back(std::move(it->second));
        m_ReassemblyBuffer.erase(it);
        ++expected;
    }
    m_NextExpectedSequence.store(expected, std::memory_order_relaxed);
    SendAck();
}

void ReliableChannel::ProcessAck(uint32_t ackSequence, uint32_t sackBitmask) {
    if (m_SendWindow.empty()) return;
    const auto first = m_SendWindow.front().packet.GetSequence();
    const auto last = m_NextSendSequence.load() - 1u;
    if (last - ackSequence >= 0x80000000u) return; // unsent sequence
    if (sackBitmask) ++m_Statistics.sacksReceived;
    const auto before = m_SendWindow.size();
    std::erase_if(m_SendWindow, [&](const PendingPacket& pending) {
        const auto seq = pending.packet.GetSequence();
        const uint32_t bit = seq - (ackSequence + 1u);
        const bool cumulative = ackSequence - seq < 0x80000000u;
        if (!cumulative && (bit >= kSackBitmaskSize || !(sackBitmask & (1u << bit)))) return false;
        if (seq == ackSequence && !pending.isRetransmission && pending.sendTime && m_NowMs != pending.sendTime)
            UpdateRtt(seq, m_NowMs - pending.sendTime, false);
        m_DupAckCounts.erase(seq);
        ++m_Statistics.packetsAcknowledged;
        InvokeOnPacketAcknowledged(seq);
        return true;
    });
    if (before == m_SendWindow.size() && ackSequence + 1u == first &&
        ++m_DupAckCounts[first] >= m_Config.dupAckThreshold) {
        FastRetransmitPacket(first);
        m_DupAckCounts.erase(first);
    }
}

void ReliableChannel::ProcessNack(uint32_t nackSequence) {
    // NACK means the receiver detected a gap; fast retransmit the missing packet
    FastRetransmitPacket(nackSequence);
}

// ─── ACK / NACK Transmission ────────────────────────────────────────────────

void ReliableChannel::SendAck() {
    Packet ackPacket(PacketType::Ack);
    uint32_t lastAck = m_NextExpectedSequence.load(std::memory_order_relaxed) - 1;
    uint32_t sackBitmask = BuildSackBitmask();
    ackPacket.Write(lastAck);
    ackPacket.Write(sackBitmask);
    m_PacketsToSend.push_back(std::move(ackPacket));
    m_LastAckSent = lastAck;
    m_PacketsSinceLastAck = 0;
    m_PendingAcks.clear();
}

void ReliableChannel::SendNack(uint32_t sequence) {
    Packet nackPacket(PacketType::Nack);
    nackPacket.Write(sequence);
    m_PacketsToSend.push_back(std::move(nackPacket));
}

// ─── Retransmission Logic ───────────────────────────────────────────────────

void ReliableChannel::CheckRetransmissions(uint32_t currentTimeMs) {
    for (auto& pending : m_SendWindow) {
        if (pending.acknowledged) {
            continue;
        }
        if (pending.sendTime == 0) {
            pending.sendTime = currentTimeMs;
            continue;
        }
        const double estimate = std::max<double>(m_SmoothedRtt * m_Config.rttTimeoutMultiplier,
                                                 m_SmoothedRtt + 4.0 * m_RttVariation);
        const auto timeout = std::max(m_Config.rttTimeoutMs,
            static_cast<uint32_t>(std::min<double>(UINT32_MAX, estimate)));
        if (currentTimeMs - pending.sendTime >= timeout) {
            if (pending.retransmitCount >= m_Config.maxRetransmissions) {
                ++m_Statistics.packetsLost;
                m_Statistics.packetLossRate = static_cast<float>(m_Statistics.packetsLost) /
                    std::max<uint64_t>(1, m_Statistics.packetsSent);
                InvokeOnPacketLost(pending.packet.GetSequence());
                pending.acknowledged = true;
                m_DupAckCounts.erase(pending.packet.GetSequence());
                // Ordered delivery cannot advance across an unrecoverable gap.
                m_IsConnected = false;
            } else {
                ++m_Statistics.timeoutRetransmits;
                RetransmitPacket(pending);
            }
        }
    }
    std::erase_if(m_SendWindow, [](const auto& p) { return p.acknowledged; });
}

void ReliableChannel::FastRetransmitPacket(uint32_t sequence) {
    for (auto& pending : m_SendWindow) {
        if (pending.packet.GetSequence() != sequence) continue;
        if (pending.retransmitCount >= m_Config.maxRetransmissions) return;
        RetransmitPacket(pending);
        ++m_Statistics.fastRetransmits;
        return;
    }
}

void ReliableChannel::RetransmitPacket(PendingPacket& pending) {
    pending.retransmitCount++;
    pending.sendTime = 0; // Will be set to current time on next transmission
    pending.isRetransmission = true;
    m_PacketsToSend.push_back(pending.packet);
    m_Statistics.packetsRetransmitted++;
    LOG_DEBUG("ReliableChannel", "Timeout retransmit for packet %u (attempt %u/%u)",
        pending.packet.GetSequence(),
        pending.retransmitCount,
        m_Config.maxRetransmissions);
}

// ─── RTT Estimation (Karn's Algorithm) ──────────────────────────────────────

void ReliableChannel::UpdateRtt(uint32_t /*sequence*/, uint32_t rtt, bool isRetransmission) {
    // Karn's Algorithm: skip RTT update if this is a retransmission
    // because we can't tell if this ACK is for the original or the retransmit
    if (isRetransmission) {
        return;
    }

    float rttFloat = static_cast<float>(rtt);
    m_RttSamples.push_back(rttFloat);
    if (m_RttSamples.size() > MAX_RTT_SAMPLES) {
        m_RttSamples.erase(m_RttSamples.begin());
    }
    if (m_SmoothedRtt == 0.0f) {
        m_SmoothedRtt = rttFloat;
        m_RttVariation = rttFloat * 0.5f;
    } else {
        float diff = std::abs(m_SmoothedRtt - rttFloat);
        m_SmoothedRtt = (1.0f - SMOOTHING_FACTOR) * m_SmoothedRtt +
            SMOOTHING_FACTOR * rttFloat;
        m_RttVariation = (1.0f - VARIATION_FACTOR) * m_RttVariation +
            VARIATION_FACTOR * diff;
    }
    m_Statistics.averageRttMs = m_SmoothedRtt;
    m_Statistics.currentRttMs = rttFloat;
    CalculateRttStatistics();
    InvokeOnRttUpdated(rttFloat);
}

void ReliableChannel::CalculateRttStatistics() {
    if (m_RttSamples.size() < 2) {
        m_Statistics.jitterMs = 0.0f;
        return;
    }
    float sum = 0.0f;
    for (size_t i = 1; i < m_RttSamples.size(); ++i) {
        sum += std::abs(m_RttSamples[i] - m_RttSamples[i - 1]);
    }
    m_Statistics.jitterMs = sum / static_cast<float>(m_RttSamples.size() - 1);
    if (m_Statistics.packetsSent > 0) {
        m_Statistics.packetLossRate =
            static_cast<float>(m_Statistics.packetsLost) /
            static_cast<float>(m_Statistics.packetsSent);
    }
}

// ─── Sequence Validation ────────────────────────────────────────────────────

bool ReliableChannel::IsSequenceValid(uint32_t sequence) const {
    uint32_t expected = m_NextExpectedSequence.load(std::memory_order_relaxed);
    return sequence - expected < m_Config.windowSize || expected - sequence <= m_Config.windowSize;
}

uint32_t ReliableChannel::BuildSackBitmask() const {
    const auto expected = m_NextExpectedSequence.load(std::memory_order_relaxed);
    uint32_t bits = 0;
    for (uint32_t bit = 0; bit < kSackBitmaskSize; ++bit)
        if (m_ReassemblyBuffer.contains(expected + bit)) bits |= 1u << bit;
    return bits;
}

void ReliableChannel::InvokeOnPacketAcknowledged(uint32_t sequence) {
    if (m_OnPacketAcknowledged) {
        m_Notifications.emplace_back([cb = m_OnPacketAcknowledged, sequence] { cb(sequence); });
    }
}

void ReliableChannel::InvokeOnPacketLost(uint32_t sequence) {
    if (m_OnPacketLost) {
        m_Notifications.emplace_back([cb = m_OnPacketLost, sequence] { cb(sequence); });
    }
}

void ReliableChannel::InvokeOnRttUpdated(float rttMs) {
    if (m_OnRttUpdated) {
        m_Notifications.emplace_back([cb = m_OnRttUpdated, rttMs] { cb(rttMs); });
    }
}

} // namespace SagaEngine::Networking
