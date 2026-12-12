// SPDX-License-Identifier: MPL-2.0
/// @file ReliableChannelLossyLinkTests.cpp
/// @brief Two ReliableChannels talking over a simulated bad link.
///
/// The unit tests in ReliableChannelTests.cpp feed one channel by hand. These
/// connect a sender and a receiver through a seeded link that drops,
/// duplicates, reorders and delays datagrams in both directions, the way
/// network-emulation test rigs (netem, clumsy) are used for game netcode.
/// Every run is deterministic: a failure reproduces with the same seed.

#include "SagaEngine/Networking/ReliableChannel.h"

#include <gtest/gtest.h>

#include <cstdint>
#include <random>
#include <vector>

namespace
{

using namespace SagaEngine::Networking;

struct LinkProfile
{
    double dropRate = 0.0;
    double duplicateRate = 0.0;
    std::uint32_t minDelayMs = 0;
    std::uint32_t maxDelayMs = 0; ///< Different delays per datagram reorder them.
};

/// One direction of a lossy link. Datagrams are copied as bytes, so the
/// receiver sees exactly what a socket would hand it.
class SimulatedLink
{
public:
    SimulatedLink(LinkProfile profile, std::uint32_t seed) : m_Profile(profile), m_Rng(seed) {}

    void Send(const Packet& packet, std::uint32_t nowMs)
    {
        if (Chance(m_Profile.dropRate))
            return;
        const int copies = Chance(m_Profile.duplicateRate) ? 2 : 1;
        for (int i = 0; i < copies; ++i)
            m_InFlight.push_back({nowMs + Delay(), packet.GetSerializedData()});
    }

    void DeliverDue(std::uint32_t nowMs, ReliableChannel& receiver)
    {
        for (std::size_t i = 0; i < m_InFlight.size();)
        {
            if (m_InFlight[i].arrivalMs <= nowMs)
            {
                const auto bytes = std::move(m_InFlight[i].bytes);
                m_InFlight.erase(m_InFlight.begin() + static_cast<std::ptrdiff_t>(i));
                receiver.Receive(bytes.data(), bytes.size());
            }
            else
            {
                ++i;
            }
        }
    }

private:
    struct Datagram
    {
        std::uint32_t arrivalMs;
        std::vector<std::uint8_t> bytes;
    };

    bool Chance(double rate) { return std::uniform_real_distribution<double>(0.0, 1.0)(m_Rng) < rate; }
    std::uint32_t Delay()
    {
        return std::uniform_int_distribution<std::uint32_t>(m_Profile.minDelayMs, m_Profile.maxDelayMs)(m_Rng);
    }

    LinkProfile m_Profile;
    std::mt19937 m_Rng;
    std::vector<Datagram> m_InFlight;
};

struct TransferResult
{
    std::vector<std::uint32_t> delivered;
    ChannelStatistics senderStats;
};

/// Sends `messageCount` numbered messages from one channel to another over
/// the given link, stepping a simulated clock in 5 ms ticks.
TransferResult Transfer(std::uint32_t messageCount, LinkProfile profile, std::uint32_t seed,
                        std::uint32_t maxSimulatedMs = 60000)
{
    ReliableChannelConfig config;
    config.windowSize = 256;
    config.maxRetransmissions = 20;
    config.rttTimeoutMs = 50;
    config.ackFrequency = 1;

    ReliableChannel sender(1);
    ReliableChannel receiver(2);
    EXPECT_TRUE(sender.Initialize(config));
    EXPECT_TRUE(receiver.Initialize(config));
    sender.SetConnected(true);
    receiver.SetConnected(true);

    SimulatedLink forward(profile, seed);
    SimulatedLink backward(profile, seed ^ 0x9E3779B9u);

    TransferResult result;
    std::uint32_t nextMessage = 0;
    // Start the clock away from zero: a send time of 0 means "not sent yet".
    for (std::uint32_t now = 1000; now < 1000 + maxSimulatedMs; now += 5)
    {
        // Feed the sender at a steady rate, like a game sending events.
        for (int i = 0; i < 4 && nextMessage < messageCount; ++i)
        {
            Packet packet(PacketType::Custom);
            packet.Write(nextMessage);
            if (!sender.Send(std::move(packet)))
                break; // Window full; try again next tick.
            ++nextMessage;
        }

        sender.Update(now);
        receiver.Update(now);
        for (const auto& packet : sender.GetPacketsToSend())
            forward.Send(packet, now);
        for (const auto& packet : receiver.GetPacketsToSend())
            backward.Send(packet, now);
        forward.DeliverDue(now, receiver);
        backward.DeliverDue(now, sender);

        for (auto& packet : receiver.GetReceivedPackets())
        {
            std::uint32_t value = 0;
            std::size_t offset = 0;
            EXPECT_TRUE(packet.Read(value, offset));
            result.delivered.push_back(value);
        }
        if (result.delivered.size() >= messageCount && nextMessage >= messageCount)
            break;
    }
    result.senderStats = sender.GetStatistics();
    return result;
}

void ExpectExactlyOnceInOrder(const TransferResult& result, std::uint32_t messageCount)
{
    ASSERT_EQ(result.delivered.size(), messageCount)
        << "lost=" << result.senderStats.packetsLost
        << " retransmitted=" << result.senderStats.packetsRetransmitted;
    for (std::uint32_t i = 0; i < messageCount; ++i)
        ASSERT_EQ(result.delivered[i], i) << "at position " << i;
}

} // namespace

TEST(ReliableChannelLossyLinkTests, CleanLinkDeliversEverythingWithoutRetransmits)
{
    const auto result = Transfer(500, LinkProfile{0.0, 0.0, 10, 10}, 1);
    ExpectExactlyOnceInOrder(result, 500);
    EXPECT_EQ(result.senderStats.packetsLost, 0u);
    EXPECT_EQ(result.senderStats.timeoutRetransmits, 0u);
}

TEST(ReliableChannelLossyLinkTests, ReorderingLinkStillDeliversInOrder)
{
    const auto result = Transfer(500, LinkProfile{0.0, 0.0, 5, 80}, 2);
    ExpectExactlyOnceInOrder(result, 500);
}

TEST(ReliableChannelLossyLinkTests, DuplicatingLinkDeliversEachMessageOnce)
{
    const auto result = Transfer(500, LinkProfile{0.0, 0.3, 10, 30}, 3);
    ExpectExactlyOnceInOrder(result, 500);
}

TEST(ReliableChannelLossyLinkTests, LossyLinkRecoversEveryMessage)
{
    const auto result = Transfer(500, LinkProfile{0.05, 0.0, 20, 40}, 4);
    ExpectExactlyOnceInOrder(result, 500);
    EXPECT_GT(result.senderStats.packetsRetransmitted, 0u);
}

// Roughly a bad mobile connection: 10% loss, some duplicates, 20-150 ms
// jitter. Several seeds, so one lucky sequence cannot hide a bug.
TEST(ReliableChannelLossyLinkTests, BadMobileLinkAcrossSeeds)
{
    for (std::uint32_t seed = 10; seed < 15; ++seed)
    {
        SCOPED_TRACE(seed);
        const auto result = Transfer(300, LinkProfile{0.10, 0.05, 20, 150}, seed);
        ExpectExactlyOnceInOrder(result, 300);
    }
}
