// SPDX-License-Identifier: MPL-2.0
/// @file EcsSnapshotCodec.cpp
/// @brief Field-level codecs for built-in components and registered custom serializers.

#include "SagaEngine/Replication/EcsSnapshotCodec.h"
#include "SagaEngine/ECS/ComponentSerializerRegistry.h"
#include "SagaEngine/ECS/Components/TransformComponent.h"
#include "SagaEngine/ECS/Components/EntityStateComponent.h"
#include "SagaEngine/ECS/Components/TintComponent.h"
#include "SagaEngine/ECS/Components/LightComponents.h"
#include "SagaEngine/ECS/StandardComponents.h"
#include "SagaShared/Replication/SnapshotContracts.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>
#include <type_traits>

namespace SagaEngine::Replication {
namespace {

template<class T, class Fields>
void Register(ECS::ComponentSerializerRegistry& registry, Fields fields)
{
    static_assert(std::endian::native == std::endian::little);
    T sample{};
    std::size_t size = 0;
    fields(sample, [&](auto&... values) { size = (sizeof(values) + ...); });
    const auto* meta = ECS::ComponentRegistry::Instance().Find(T::kTypeId);
    registry.Register<T>(T::kTypeId, meta->name.c_str(),
        [=](const T& value, void* buffer, std::size_t capacity) -> std::size_t {
            if (capacity < size) return 0;
            auto* out = static_cast<uint8_t*>(buffer);
            const auto write = [&](const auto& field) {
                std::memcpy(out, &field, sizeof(field));
                out += sizeof(field);
            };
            fields(value, [&](const auto&... values) { (write(values), ...); });
            return size;
        },
        [=](T& value, const void* buffer, std::size_t length) -> std::size_t {
            if (length != size) return 0;
            auto* in = static_cast<const uint8_t*>(buffer);
            const auto read = [&](auto& field) {
                if constexpr (std::is_same_v<std::remove_reference_t<decltype(field)>, bool>)
                    if (*in > 1) return false;
                std::memcpy(&field, in, sizeof(field));
                in += sizeof(field);
                return true;
            };
            bool ok = false;
            fields(value, [&](auto&... values) { ok = (read(values) && ...); });
            return ok ? size : 0;
        }, [size] { return size; });
}

const ECS::Serializer* Codec(ECS::ComponentTypeId type)
{
    static ECS::ComponentSerializerRegistry builtins;
    static const bool registered = [] {
        ECS::EnsureStandardComponentsRegistered();
        // dont send struct padding or the local dirty flags
        Register<ECS::TransformComponent>(builtins, [](auto& c, auto fields) {
            auto& t = c.transform;
            fields(t.position.x, t.position.y, t.position.z, t.rotation.x, t.rotation.y,
                   t.rotation.z, t.rotation.w, t.scale.x, t.scale.y, t.scale.z);
        });
        Register<ECS::EntityStateComponent>(builtins, [](auto& c, auto fields) { fields(c.active, c.visible); });
        Register<ECS::TintComponent>(builtins, [](auto& c, auto fields) { fields(c.rgba); });
        Register<ECS::DirectionalLightComponent>(builtins, [](auto& c, auto fields) {
            fields(c.color, c.intensity, c.castsShadows);
        });
        Register<ECS::LocalLightComponent>(builtins, [](auto& c, auto fields) {
            fields(c.spot, c.color, c.intensity, c.range, c.innerConeDegrees, c.outerConeDegrees);
        });
        return true;
    }();
    (void)registered;
    if (auto* codec = builtins.GetSerializer(type)) return codec;
    return ECS::ComponentSerializerRegistry::Instance().GetSerializer(type);
}

} // namespace

bool HasSnapshotCodec(ECS::ComponentTypeId type)
{
    return Codec(type) != nullptr;
}

bool CaptureEntity(const ECS::WorldState& world, ECS::EntityHandle handle, EntityDelta& image)
{
    const auto signature = world.GetArchetype(handle);
    if (!signature) return false;
    EntityDelta result;
    result.entityId = handle.id;
    result.generation = handle.version;
    result.isNew = true;
    for (const auto type : signature->GetComponentTypes())
    {
        const auto* codec = Codec(type);
        if (!codec) continue;
        const auto* block = world.GetBlock(type);
        const auto* meta = ECS::ComponentRegistry::Instance().Find(type);
        const auto size = codec->GetSerializedSize();
        if (!block || !meta || !block->Matches(meta) || !meta->writeDefault || type > UINT16_MAX ||
            size == 0 || size > UINT16_MAX || result.components.size() >= SagaShared::Replication::kMaxEntityComponents)
            return false;
        const auto* value = block->data.data() + block->entityToSlot.at(handle.id) * block->stride;
        ComponentData data{type, std::vector<uint8_t>(size)};
        if (codec->Serialize(value, data.bytes.data(), size) != size) return false;
        result.components.push_back(std::move(data));
    }
    image = std::move(result);
    return true;
}

EntityDelta CompareImage(const EntityDelta& image, const EntityDelta* previous)
{
    if (!previous || image.entityId != previous->entityId || image.generation != previous->generation ||
        !std::equal(image.components.begin(), image.components.end(),
                    previous->components.begin(), previous->components.end(),
                    [](const auto& a, const auto& b) { return a.typeId == b.typeId; }))
        return image;

    EntityDelta patch;
    patch.entityId = image.entityId;
    patch.generation = image.generation;
    patch.versioned = true;
    for (std::size_t i = 0; i < image.components.size(); ++i)
        if (image.components[i].bytes != previous->components[i].bytes)
            patch.components.push_back(image.components[i]);
    return patch;
}

bool IsSmallTranslation(const EntityDelta& change, const EntityDelta& previous,
                        ECS::ComponentTypeId requiredType, float distance)
{
    if (change.isNew || change.isTombstone || change.entityId != previous.entityId ||
        change.generation != previous.generation || change.components.size() != 1 ||
        change.components.front().typeId != ECS::TransformComponent::kTypeId ||
        !std::isfinite(distance) || distance <= 0) return false;

    const ComponentData* pose = nullptr;
    bool eligible = false;
    for (const auto& component : previous.components)
    {
        if (component.typeId == ECS::TransformComponent::kTypeId) pose = &component;
        if (component.typeId == requiredType) eligible = true;
    }
    if (!pose || !eligible) return false;

    const auto* codec = Codec(ECS::TransformComponent::kTypeId);
    ECS::TransformComponent before{}, after{};
    const auto read = [codec](const ComponentData& data, ECS::TransformComponent& value) {
        const auto& bytes = data.bytes;
        return codec && !bytes.empty() &&
               codec->Deserialize(&value, bytes.data(), bytes.size()) == bytes.size();
    };
    if (!read(*pose, before) || !read(change.components.front(), after)) return false;
    const auto& a = before.transform;
    const auto& b = after.transform;
    return a.rotation == b.rotation && a.scale == b.scale &&
           (a.position - b.position).Length() <= distance;
}

bool RestoreComponent(ECS::WorldState& world, ECS::EntityId entity, ECS::ComponentTypeId type,
                      std::span<const uint8_t> bytes)
{
    const auto* codec = Codec(type);
    const auto* meta = ECS::ComponentRegistry::Instance().Find(type);
    if (!codec || !meta || !meta->writeDefault || bytes.empty() || bytes.size() != codec->GetSerializedSize())
        return false;
    std::vector<uint8_t, ECS::detail::ComponentAllocator<uint8_t>> value(
        meta->size, ECS::detail::ComponentAllocator<uint8_t>{meta->alignment});
    meta->writeDefault(value.data());
    if (codec->Deserialize(value.data(), bytes.data(), bytes.size()) != bytes.size()) return false;
    return world.WriteComponentRaw(entity, type, value) != nullptr;
}

} // namespace SagaEngine::Replication
