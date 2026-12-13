// SPDX-License-Identifier: MPL-2.0
#include "SagaEngine/ServerAuthority/Simulation/PhysicsReplication.h"
#include "SagaEngine/ServerAuthority/Simulation/PhysicsAuthority.h"
#include "SagaEngine/ECS/ComponentSerializerRegistry.h"
#include "SagaEngine/ECS/StandardComponents.h"

#include <bit>
#include <cstring>
#include <mutex>
#include <stdexcept>
#include <type_traits>

namespace SagaEngine::ServerAuthority::Simulation
{
namespace
{
// Version 1, little endian. Never copy struct padding, solver IDs or ownership.
static_assert(std::endian::native == std::endian::little && sizeof(float) == 4);
constexpr std::uint8_t kVersion = 1;
constexpr std::size_t kBodyBytes = 44;   // 4 header + 8 generation + 24 shape + 8 filter
constexpr std::size_t kMotionBytes = 30; // 2 header + 4 serial + 24 velocities

template<class T>
void Put(std::uint8_t*& dst, T value)
{
    static_assert(std::is_arithmetic_v<T>);
    std::memcpy(dst, &value, sizeof(T));
    dst += sizeof(T);
}

template<class T>
void Get(const std::uint8_t*& src, T& value)
{
    static_assert(std::is_arithmetic_v<T>);
    std::memcpy(&value, src, sizeof(T));
    src += sizeof(T);
}

void Put(std::uint8_t*& dst, Math::Vec3 v)
{
    Put(dst, v.x);
    Put(dst, v.y);
    Put(dst, v.z);
}

void Get(const std::uint8_t*& src, Math::Vec3& v)
{
    Get(src, v.x);
    Get(src, v.y);
    Get(src, v.z);
}

bool Valid(const ReplicatedBody& body)
{
    const auto& p = body.shape.params;
    if (!body.generation || body.type > Physics::BodyType::Kinematic ||
        !body.shape.offset.IsFinite() || !p.IsFinite() || p.x <= 0) return false;
    switch (body.shape.type)
    {
        case Physics::ShapeType::Sphere: return true;
        case Physics::ShapeType::Box: return p.y > 0 && p.z > 0;
        case Physics::ShapeType::Capsule: return p.y >= 0;
        default: return false;
    }
}

std::size_t WriteBody(const ReplicatedBody& b, void* buffer, std::size_t capacity)
{
    if (!buffer || capacity < kBodyBytes || !Valid(b)) return 0;
    auto* dst = static_cast<std::uint8_t*>(buffer);
    *dst++ = kVersion;
    *dst++ = static_cast<std::uint8_t>(b.type);
    *dst++ = static_cast<std::uint8_t>(b.shape.type);
    *dst++ = static_cast<std::uint8_t>(b.trigger);
    Put(dst, b.generation);
    Put(dst, b.shape.params);
    Put(dst, b.shape.offset);
    Put(dst, b.filter.layer);
    Put(dst, b.filter.mask);
    return kBodyBytes;
}

std::size_t ReadBody(ReplicatedBody& out, const void* buffer, std::size_t size)
{
    const auto* src = static_cast<const std::uint8_t*>(buffer);
    if (!src || size != kBodyBytes || src[0] != kVersion || src[3] > 1) return 0;
    ReplicatedBody b;
    b.type = static_cast<Physics::BodyType>(src[1]);
    b.shape.type = static_cast<Physics::ShapeType>(src[2]);
    b.trigger = src[3] != 0;
    src += 4;
    Get(src, b.generation);
    Get(src, b.shape.params);
    Get(src, b.shape.offset);
    Get(src, b.filter.layer);
    Get(src, b.filter.mask);
    if (!Valid(b)) return 0;
    out = b;
    return kBodyBytes;
}

std::size_t WriteMotion(const ReplicatedMotion& m, void* buffer, std::size_t capacity)
{
    if (!buffer || capacity < kMotionBytes || !m.linear.IsFinite() || !m.angular.IsFinite()) return 0;
    auto* dst = static_cast<std::uint8_t*>(buffer);
    *dst++ = kVersion;
    *dst++ = static_cast<std::uint8_t>(m.asleep);
    Put(dst, m.teleportSerial);
    Put(dst, m.linear);
    Put(dst, m.angular);
    return kMotionBytes;
}

std::size_t ReadMotion(ReplicatedMotion& out, const void* buffer, std::size_t size)
{
    const auto* src = static_cast<const std::uint8_t*>(buffer);
    if (!src || size != kMotionBytes || src[0] != kVersion || src[1] > 1) return 0;
    ReplicatedMotion m;
    m.asleep = src[1] != 0;
    src += 2;
    Get(src, m.teleportSerial);
    Get(src, m.linear);
    Get(src, m.angular);
    if (!m.linear.IsFinite() || !m.angular.IsFinite()) return 0;
    out = m;
    return kMotionBytes;
}

template<class T, std::size_t Bytes, class Write, class Read>
void Register(const char* name, Write write, Read read)
{
    auto& types = ECS::ComponentRegistry::Instance();
    if (!types.IsRegistered<T>()) types.Register<T>(T::kTypeId, name);
    const auto* meta = types.Find(T::kTypeId);
    if (!meta || meta->type != typeid(T) || meta->name != name)
        throw std::logic_error("Conflicting physics component registration");
    auto& codecs = ECS::ComponentSerializerRegistry::Instance();
    if (!codecs.GetSerializer(T::kTypeId))
        codecs.Register<T>(T::kTypeId, name, write, read, [] { return Bytes; });
}
} // namespace

void RegisterPhysicsReplication()
{
    static std::mutex mutex;
    std::lock_guard lock(mutex);
    ECS::EnsureStandardComponentsRegistered();
    auto& types = ECS::ComponentRegistry::Instance();
    if (!types.IsRegistered<PhysicsMotion>()) types.Register<PhysicsMotion>(4101, "PhysicsMotion");
    Register<ReplicatedBody, kBodyBytes>("ReplicatedBody", WriteBody, ReadBody);
    Register<ReplicatedMotion, kMotionBytes>("ReplicatedMotion", WriteMotion, ReadMotion);
}
} // namespace SagaEngine::ServerAuthority::Simulation
