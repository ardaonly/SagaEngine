// SPDX-License-Identifier: MPL-2.0
/// @file ComponentStorageTests.cpp
/// @brief Component identity, storage and serialization tests.

#include "SagaEngine/ECS/ComponentSerializerRegistry.h"
#include "SagaEngine/ECS/WorldState.h"

#include <gtest/gtest.h>
#include <cstring>
#include <utility>

namespace SagaEngine::ECS {
namespace {

struct Count { uint32_t value; };
struct Unknown { uint32_t value; };
struct alignas(64) Batch { uint32_t values[16]; };

constexpr ComponentTypeId countId = 0x71710001;
constexpr ComponentTypeId batchId = 0x71710002;

class ComponentStorageTests : public ::testing::Test
{
protected:
    void SetUp() override
    {
        auto& registry = ComponentRegistry::Instance();
        if (!registry.IsRegistered<Count>())
            registry.Register<Count>(countId, "StorageCount");
        if (!registry.IsRegistered<Batch>())
            registry.Register<Batch>(batchId, "StorageBatch");
    }
};

TEST_F(ComponentStorageTests, DenseBytesDistinguishLiveRowsFromRetainedCapacity)
{
    WorldState world;
    const auto entity = world.CreateEntity();
    world.AddComponent<Batch>(entity);
    world.AddComponent<Count>(entity);
    const auto stats = world.DenseStorage();
    EXPECT_EQ(stats.payloadBytes, sizeof(Batch) + sizeof(Count));
    EXPECT_EQ(stats.metadataBytes, 2 * (sizeof(EntityId) + sizeof(uint64_t)));
    EXPECT_GE(stats.reservedBytes, stats.payloadBytes + stats.metadataBytes);
    ASSERT_TRUE(world.DestroyEntity(entity));
    EXPECT_EQ(world.DenseStorage().payloadBytes, 0u);
    EXPECT_EQ(world.DenseStorage().metadataBytes, 0u);
    EXPECT_EQ(world.DenseStorage().reservedBytes, stats.reservedBytes);
}

TEST_F(ComponentStorageTests, LegacyArraysUseTheSameIdsAndReplaceDuplicateEntries)
{
    TypedComponentArray<Count> array;
    EXPECT_EQ(GetComponentTypeId<Count>(), countId);
    EXPECT_EQ(array.GetTypeId(), countId);
    const auto first = array.AddComponent(1, {10});
    array.AddComponent(2, {20});
    EXPECT_EQ(array.AddComponent(1, {30}), first);
    ASSERT_EQ(array.GetCount(), 2u);
    EXPECT_EQ(array.GetComponent(first).value, 30u);
    array.RemoveComponent(1);
    EXPECT_FALSE(array.HasEntity(1));
    ASSERT_EQ(array.GetCount(), 1u);
    EXPECT_EQ(array.GetEntityAtIndex(0), 2u);
    ASSERT_NE(array.GetComponentForEntity(2), nullptr);
    EXPECT_EQ(array.GetComponentForEntity(2)->value, 20u);
}

TEST_F(ComponentStorageTests, InvalidIdCannotPartiallyRegisterAType)
{
    struct Reserved { uint32_t value; };
    auto& registry = ComponentRegistry::Instance();
    EXPECT_THROW(registry.Register<Reserved>(INVALID_COMPONENT_TYPE, "Reserved"), std::logic_error);
    EXPECT_FALSE(registry.IsRegistered<Reserved>());
    EXPECT_FALSE(registry.IsIdTaken(INVALID_COMPONENT_TYPE));
    EXPECT_THROW(registry.Register<Reserved>(countId, "Reserved"), std::logic_error);
    EXPECT_EQ(registry.GetId<Count>(), countId);
}

TEST_F(ComponentStorageTests, MissingReadsAreEmptyAndWritesStillRequireRegistration)
{
    WorldState world;
    const auto entity = world.CreateEntity();
    const auto before = world.Serialize();
    EXPECT_EQ(world.GetComponent<Unknown>(entity), nullptr);
    EXPECT_EQ(std::as_const(world).GetComponent<Unknown>(entity), nullptr);
    EXPECT_FALSE(world.HasComponent<Unknown>(entity));
    EXPECT_NO_THROW(world.RemoveComponent<Unknown>(entity));
    EXPECT_THROW(world.AddComponent<Unknown>(entity), std::logic_error);
    EXPECT_THROW((void)GetComponentTypeId<Unknown>(), std::logic_error);
    EXPECT_EQ(world.Serialize(), before);
}

TEST_F(ComponentStorageTests, OveralignedStorageSurvivesGrowthSwapCopyAndRestore)
{
    WorldState world;
    for (uint32_t i = 1; i <= 65; ++i)
    {
        const auto handle = world.CreateEntity();
        Batch batch{};
        batch.values[0] = i;
        const auto* bytes = reinterpret_cast<const uint8_t*>(&batch);
        auto* raw = world.WriteComponentRaw(handle.id, batchId, {bytes, sizeof(batch)});
        ASSERT_NE(raw, nullptr);
        ASSERT_EQ(reinterpret_cast<uintptr_t>(raw) % alignof(Batch), 0u);
    }
    world.RemoveComponent<Batch>(1);
    const auto copy = world;
    const auto restored = WorldState::Deserialize(world.Serialize());
    for (const auto* current : {&std::as_const(world), &copy, &restored})
    {
        EXPECT_FALSE(current->HasComponent<Batch>(1));
        for (uint32_t i = 2; i <= 65; ++i)
        {
            const auto* value = current->GetComponent<Batch>(i);
            ASSERT_NE(value, nullptr);
            ASSERT_EQ(reinterpret_cast<uintptr_t>(value) % alignof(Batch), 0u);
            EXPECT_EQ(value->values[0], i);
        }
        EXPECT_EQ(current->Hash(), world.Hash());
    }
}

TEST_F(ComponentStorageTests, StorageUsesRegisteredMetadataForTypedAndRawWrites)
{
    const auto* info = ComponentRegistry::Instance().Find(batchId);
    ASSERT_NE(info, nullptr);
    EXPECT_EQ(info->type, std::type_index(typeid(Batch)));
    EXPECT_EQ(info->size, sizeof(Batch));
    EXPECT_EQ(info->alignment, alignof(Batch));
    EXPECT_EQ(info->name, "StorageBatch");

    WorldState world;
    const auto first = world.CreateEntity();
    const auto second = world.CreateEntity();
    auto& batch = world.AddComponent<Batch>(first);
    batch.values[0] = 99;
    const auto* data = reinterpret_cast<const uint8_t*>(&batch);
    EXPECT_EQ(world.WriteComponentRaw(first.id, batchId, {data, sizeof(Count)}), nullptr);
    ASSERT_NE(world.WriteComponentRaw(second.id, batchId, {data, sizeof(Batch)}), nullptr);
    ASSERT_NE(world.GetComponent<Batch>(second), nullptr);
    EXPECT_EQ(world.GetComponent<Batch>(second)->values[0], 99u);
    EXPECT_EQ(world.ComponentTypes(), 1u);
    EXPECT_EQ(world.TotalComponents(), 2u);
}

TEST_F(ComponentStorageTests, UnknownRawBlocksRoundTripWithoutBecomingTypedComponents)
{
    WorldState world;
    const auto first = world.CreateEntity();
    const uint8_t bytes[] = {4, 3, 2, 1};
    constexpr ComponentTypeId opaque = 0x71710003;
    ASSERT_NE(world.WriteComponentRaw(first.id, opaque, bytes), nullptr);
    const auto restored = WorldState::Deserialize(world.Serialize());
    EXPECT_EQ(restored.Serialize(), world.Serialize());
    EXPECT_EQ(restored.ComponentSize(opaque), sizeof(bytes));
    EXPECT_FALSE(restored.HasComponent<Count>(first.id));
    EXPECT_EQ(restored.GetComponent<Unknown>(first.id), nullptr);
}

TEST_F(ComponentStorageTests, SerializerChecksIdentityAndPreservesTheFirstRegistration)
{
    ComponentSerializerRegistry serializers;
    auto write = [](const Count& value, void* dst, size_t capacity) -> size_t {
        if (capacity < sizeof(value)) return 0;
        std::memcpy(dst, &value, sizeof(value));
        return sizeof(value);
    };
    auto read = [](Count& value, const void* src, size_t length) -> size_t {
        if (length < sizeof(value)) return 0;
        std::memcpy(&value, src, sizeof(value));
        return sizeof(value);
    };
    auto size = [] { return sizeof(Count); };
    EXPECT_THROW(serializers.Register<Count>(batchId, "StorageBatch", write, read, size), std::logic_error);
    EXPECT_THROW(serializers.Register<Count>(countId, "Other", write, read, size), std::logic_error);
    EXPECT_THROW(serializers.Register<Count>(countId, "StorageCount", {}, read, size), std::logic_error);
    EXPECT_EQ(serializers.GetComponentCount(), 0u);
    serializers.Register<Count>(countId, "StorageCount", write, read, size);
    const auto* codec = serializers.GetSerializer(countId);
    ASSERT_NE(codec, nullptr);
    EXPECT_THROW(serializers.Register<Count>(countId, "StorageCount", write, read, size), std::logic_error);
    EXPECT_EQ(serializers.GetSerializer(countId), codec);
    EXPECT_EQ(serializers.GetComponentTypeId("StorageCount"), countId);
    EXPECT_STREQ(serializers.GetComponentName(countId), "StorageCount");
    Count source{87}, result{};
    uint8_t bytes[sizeof(Count)]{};
    ASSERT_EQ(codec->Serialize(&source, bytes, sizeof(bytes)), sizeof(bytes));
    ASSERT_EQ(codec->Deserialize(&result, bytes, sizeof(bytes)), sizeof(bytes));
    EXPECT_EQ(result.value, source.value);
    serializers.Reset();
    EXPECT_EQ(serializers.GetComponentCount(), 0u);
    EXPECT_EQ(serializers.GetSerializer(countId), nullptr);
    EXPECT_EQ(serializers.GetComponentTypeId("StorageCount"), INVALID_COMPONENT_TYPE);
}

} // namespace
} // namespace SagaEngine::ECS
