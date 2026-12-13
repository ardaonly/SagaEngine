// SPDX-License-Identifier: MPL-2.0
/// @file ReplicationTests.cpp
/// @brief Unit tests for replication manager behavior.

#include "SagaEngine/Replication/ReplicationManager.h"
#include "SagaEngine/Simulation/WorldState.h"
#include "SagaEngine/Simulation/Authority.h"
#include "SagaEngine/ECS/Component.h"

#include <gtest/gtest.h>
#include <cstring>
#include <mutex>
#include <memory>
#include "SagaEngine/Replication/SnapshotBuilder.h"
#include "SagaEngine/Replication/WorldSnapshotWire.h"

using namespace SagaEngine::Replication;

struct TestPositionComponent
{
    float x{0.0f};
    float y{0.0f};
    float z{0.0f};
};

struct TestHealthComponent
{
    float current{100.0f};
    float max{100.0f};
};

class ReplicationTest : public ::testing::Test
{
protected:
    std::unique_ptr<ReplicationManager> _replication;
    std::unique_ptr<SagaEngine::Simulation::WorldState> _world;
    std::unique_ptr<SagaEngine::Simulation::AuthorityManager> _authority;

    void SetUp() override
    {
        static std::once_flag once;
        std::call_once(once, []()
        {
            auto& componentRegistry = SagaEngine::ECS::ComponentRegistry::Instance();
            componentRegistry.Register<TestPositionComponent>(600001, "TestPositionComponent");
            componentRegistry.Register<TestHealthComponent>(600002, "TestHealthComponent");
        });

        _replication = std::make_unique<ReplicationManager>();
        _world = std::make_unique<SagaEngine::Simulation::WorldState>();

        _replication->Initialize(100);
        _replication->SetWorldState(_world.get());
        _replication->SetAuthorityManager(nullptr);
    }

    void TearDown() override
    {
        _replication->Shutdown();
    }
};

TEST_F(ReplicationTest, Initialize)
{
    EXPECT_EQ(_replication->GetReplicationFrequency(), 20.0f);
}

TEST_F(ReplicationTest, SetReplicationFrequency)
{
    _replication->SetReplicationFrequency(30.0f);
    EXPECT_EQ(_replication->GetReplicationFrequency(), 30.0f);
}

TEST_F(ReplicationTest, AddClient)
{
    _replication->AddClient(1);
    EXPECT_TRUE(_replication->HasClient(1));
}

TEST_F(ReplicationTest, RegisterEntity)
{
    auto entity = _world->CreateEntity();
    _replication->RegisterEntityForReplication(entity.id);
    EXPECT_TRUE(_world->IsAlive(entity.id));
}

TEST_F(ReplicationTest, MarkComponentDirty)
{
    _replication->AddClient(1);

    auto entity = _world->CreateEntity();
    _replication->RegisterEntityForReplication(entity.id);

    auto typeId = SagaEngine::ECS::ComponentRegistry::Instance().GetId<TestPositionComponent>();
    _replication->MarkComponentDirty(entity.id, typeId);

    _replication->GatherDirtyEntities(0.0f, true);

    bool sent = false;
    _replication->SendUpdates(1, [&](const uint8_t*, std::size_t)
    {
        sent = true;
    });

    EXPECT_TRUE(sent);
}

TEST_F(ReplicationTest, RPCRegistration)
{
    _replication->AddClient(1);

    bool rpcCalled = false;
    const uint32_t rpcId = _replication->RegisterRPC("TestRPC",
        [&](ClientId, EntityId, const uint8_t*, std::size_t)
        {
            rpcCalled = true;
        },
        false);

    _replication->ReceiveRPC(1, rpcId, 0, nullptr, 0);
    EXPECT_TRUE(rpcCalled);
}

TEST_F(ReplicationTest, AuthorityValidation)
{
    _replication->AddClient(1);

    bool rpcCalled = false;
    const uint32_t rpcId = _replication->RegisterRPC("AuthRPC",
        [&](ClientId, EntityId, const uint8_t*, std::size_t)
        {
            rpcCalled = true;
        },
        true);

    _replication->ReceiveRPC(1, rpcId, 0, nullptr, 0);
    EXPECT_TRUE(rpcCalled);
}

TEST_F(ReplicationTest, UnregisterEntity)
{
    _replication->AddClient(1);

    auto entity = _world->CreateEntity();
    _replication->RegisterEntityForReplication(entity.id);
    _replication->UnregisterEntity(entity.id);

    bool sent = false;
    _replication->SendUpdates(1, [&](const uint8_t*, std::size_t)
    {
        sent = true;
    });

    EXPECT_FALSE(sent);
}

TEST_F(ReplicationTest, MultipleClients)
{
    _replication->AddClient(1);
    _replication->AddClient(2);

    auto entity = _world->CreateEntity();
    _replication->RegisterEntityForReplication(entity.id);

    auto typeId = SagaEngine::ECS::ComponentRegistry::Instance().GetId<TestHealthComponent>();
    _replication->MarkComponentDirty(entity.id, typeId);

    _replication->GatherDirtyEntities(0.0f, true);

    int client1Sent = 0;
    int client2Sent = 0;

    _replication->SendUpdates(1, [&](const uint8_t*, std::size_t)
    {
        ++client1Sent;
    });
    _replication->SendUpdates(2, [&](const uint8_t*, std::size_t)
    {
        ++client2Sent;
    });

    EXPECT_EQ(client1Sent, 1);
    EXPECT_EQ(client2Sent, 1);
}

TEST_F(ReplicationTest, Shutdown)
{
    _replication->Shutdown();

    auto entity = _world->CreateEntity();
    _replication->RegisterEntityForReplication(entity.id);

    bool sent = false;
    _replication->SendUpdates(1, [&](const uint8_t*, std::size_t)
    {
        sent = true;
    });

    EXPECT_FALSE(sent);
}

TEST_F(ReplicationTest, ComponentSerialization)
{
    _replication->AddClient(1);

    auto entity = _world->CreateEntity();
    _replication->RegisterEntityForReplication(entity.id);

    TestPositionComponent pos{1.0f, 2.0f, 3.0f};
    _world->AddComponent<TestPositionComponent>(entity.id, pos);

    auto typeId = SagaEngine::ECS::ComponentRegistry::Instance().GetId<TestPositionComponent>();
    _replication->MarkComponentDirty(entity.id, typeId);

    _replication->GatherDirtyEntities(0.0f, true);

    bool sent = false;
    std::size_t sentSize = 0;
    _replication->SendUpdates(1, [&](const uint8_t*, std::size_t size)
    {
        sent = size > 0;
        sentSize = size;
    });

    EXPECT_TRUE(sent);
    EXPECT_GT(sentSize, 0u);
}

TEST_F(ReplicationTest, RemoveClient)
{
    _replication->AddClient(1);
    EXPECT_TRUE(_replication->HasClient(1));

    _replication->RemoveClient(1);
    EXPECT_FALSE(_replication->HasClient(1));
}


TEST_F(ReplicationTest, OversizeBatchPreservesUnsentComponentIds)
{
    using SagaEngine::Networking::Packet;
    constexpr unsigned count = 350;
    _replication->AddClient(1);
    auto entity = _world->CreateEntity();
    _replication->RegisterEntityForReplication(entity.id);
    for (unsigned i = 1; i <= count; ++i)
        _replication->MarkComponentDirty(entity.id, i);
    _replication->GatherDirtyEntities(0, true);

    std::unordered_set<ComponentTypeId> delivered;
    unsigned packets = 0;
    for (unsigned attempt = 0; attempt < 3; ++attempt)
    {
        _replication->SendUpdates(1, [&](const uint8_t* data, size_t size) {
            ++packets;
            EXPECT_LE(size, 1200u);
            Packet packet;
            ASSERT_TRUE(Packet::Deserialize(data, size, packet));
            size_t offset = 0;
            uint32_t entities = 0;
            ASSERT_TRUE(packet.Read(entities, offset));
            ASSERT_EQ(entities, 1u);
            EntityId id = 0;
            uint16_t components = 0;
            ASSERT_TRUE(packet.Read(id, offset));
            ASSERT_EQ(id, entity.id);
            ASSERT_TRUE(packet.Read(components, offset));
            for (unsigned n = 0; n < components; ++n)
            {
                ComponentTypeId type = 0;
                ASSERT_TRUE(packet.Read(type, offset));
                EXPECT_TRUE(delivered.insert(type).second);
            }
            uint32_t trailerSize = 0;
            ASSERT_TRUE(packet.Read(trailerSize, offset));
            EXPECT_EQ(offset + trailerSize, packet.GetPayloadSize());
        });
    }
    EXPECT_EQ(packets, 2u);
    EXPECT_EQ(delivered.size(), count);
}

TEST(SnapshotWire, BothHeadersUseTheSameBuilderAndPreserveWireBytes)
{
    SnapshotBuilder builder;
    builder.beginSnapshot(10, 42);
    const std::uint8_t payload[]{1,2,3};
    builder.addEntity(11, 2, COMPONENT_TRANSFORM, payload, sizeof(payload));
    const std::unique_ptr<std::uint8_t[]> full{builder.finalize()};
    const std::unique_ptr<std::uint8_t[]> delta{builder.buildDelta(9)};
    ASSERT_TRUE(full);
    ASSERT_TRUE(delta);
    WorldSnapshotHeader f;
    DeltaSnapshotHeader d;
    std::memcpy(&f, full.get(), sizeof(f));
    std::memcpy(&d, delta.get(), sizeof(d));
    EXPECT_EQ(f.sequenceNumber, 10u);
    EXPECT_EQ(f.timestamp, 42u);
    EXPECT_EQ(d.sequenceNumber, 10u);
    EXPECT_EQ(d.baseSequenceNumber, 9u);
    EXPECT_EQ(f.totalPayloadSize, 23u);
    EXPECT_EQ(d.totalPayloadSize, 35u);
    // Independent CRC-32 fixtures for the little-endian records above.
    EXPECT_EQ(f.checksum, 0x3a7cb623u);
    EXPECT_EQ(d.checksum, 0x33f141dcu);
}
