// SPDX-License-Identifier: MPL-2.0
/// @file RuntimeNetSessionDetail.h
/// @brief The channels, limits and wire readers and writers the
///        RuntimeNetSession*.cpp files share. Private to them.

#pragma once

#include "RuntimeNetSession.h"
#include "RuntimeRouterPort.h"
#include <SagaEngine/Core/Log/Log.h>
#include <SagaEngine/Scripting/WorldStateScriptWorld.hpp>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <type_traits>
#include <utility>

namespace SagaRuntimeApp
{
namespace Net = SagaEngine::Networking;
namespace Replay = SagaEngine::Replay;
using Replay::NetEventKind;
using Replay::WorldRecordResult;
namespace Scripting = SagaEngine::Scripting;

} // namespace SagaRuntimeApp

namespace SagaRuntimeApp::RuntimeNetSessionDetail
{
constexpr const char* kTag = "SagaRuntime.Net";

constexpr std::uint16_t kPlayersChannel = 1;
constexpr std::uint16_t kWorldChannel = 2;
constexpr std::uint16_t kStateChannel = 3;
constexpr std::uint16_t kOwnerChannel = 4;
constexpr std::uint16_t kMovesChannel = 5;
constexpr std::uint16_t kSpeedChannel = 8;

constexpr std::size_t kMessageBudget = 1100;

enum EntityField : std::uint8_t
{
    kFieldFlags = 1 << 0,
    kFieldPosition = 1 << 1,
    kFieldRotation = 1 << 2,
    kFieldScale = 1 << 3,
    kFieldColor = 1 << 4,
    kFieldDestroyed = 1 << 5,
    /// The object left the player's range: hidden there until it is back.
    kFieldOutOfRange = 1 << 6,
};

enum PlayersOp : std::uint8_t { kPlayerJoined = 1, kPlayerLeft = 2, kYouAre = 3 };

constexpr float kEpsilon = 1e-4F;

// ─── Byte writer / reader ───────────────────────────────────────────────────
// Values are written in the machine's byte order. Every platform Saga runs on
// is little-endian.

class Writer
{
public:
    template <typename T> void Put(const T& value)
    {
        static_assert(std::is_trivially_copyable_v<T>);
        const auto* bytes = reinterpret_cast<const std::uint8_t*>(&value);
        data_.insert(data_.end(), bytes, bytes + sizeof(T));
    }
    template <typename T, std::size_t N> void Put(const std::array<T, N>& values)
    {
        for (const auto& value : values) Put(value);
    }
    void PutString(std::string_view text)
    {
        const auto size = static_cast<std::uint16_t>(std::min<std::size_t>(text.size(), 0xFFFF));
        Put(size);
        data_.insert(data_.end(), text.begin(), text.begin() + size);
    }
    [[nodiscard]] std::size_t Size() const noexcept { return data_.size(); }
    [[nodiscard]] bool Empty() const noexcept { return data_.empty(); }
    [[nodiscard]] const std::vector<std::uint8_t>& Bytes() const noexcept { return data_; }
    void Clear() { data_.clear(); }

private:
    std::vector<std::uint8_t> data_;
};

class Reader
{
public:
    explicit Reader(std::span<const std::uint8_t> bytes) : bytes_(bytes) {}
    template <typename T> bool Get(T& value)
    {
        static_assert(std::is_trivially_copyable_v<T>);
        if (offset_ + sizeof(T) > bytes_.size()) return false;
        std::memcpy(&value, bytes_.data() + offset_, sizeof(T));
        offset_ += sizeof(T);
        return true;
    }
    template <typename T, std::size_t N> bool Get(std::array<T, N>& values)
    {
        for (auto& value : values)
            if (!Get(value)) return false;
        return true;
    }
    bool GetString(std::string& text)
    {
        std::uint16_t size = 0;
        if (!Get(size) || offset_ + size > bytes_.size()) return false;
        text.assign(reinterpret_cast<const char*>(bytes_.data() + offset_), size);
        offset_ += size;
        return true;
    }
    [[nodiscard]] bool AtEnd() const noexcept { return offset_ >= bytes_.size(); }

private:
    std::span<const std::uint8_t> bytes_;
    std::size_t offset_ = 0;
};

template <std::size_t N>
inline bool Near(const std::array<float, N>& a, const std::array<float, N>& b, float epsilon = kEpsilon)
{
    for (std::size_t i = 0; i < N; ++i)
        if (std::fabs(a[i] - b[i]) > epsilon) return false;
    return true;
}

inline std::array<float, 3> V(const Scripting::ScriptVector3& v) { return {v.x, v.y, v.z}; }
inline Scripting::ScriptVector3 V(const std::array<float, 3>& v) { return {v[0], v[1], v[2]}; }
inline std::array<float, 4> Q(const Scripting::ScriptQuaternion& q) { return {q.x, q.y, q.z, q.w}; }
inline Scripting::ScriptQuaternion Q(const std::array<float, 4>& q) { return {q[0], q[1], q[2], q[3]}; }

inline float Distance(const std::array<float, 3>& a, const std::array<float, 3>& b)
{
    const float x = a[0] - b[0], y = a[1] - b[1], z = a[2] - b[2];
    return std::sqrt(x * x + y * y + z * z);
}

/// Same rotation, allowing for q and -q.
inline bool SameRotation(const std::array<float, 4>& a, const std::array<float, 4>& b)
{
    if (Near(a, b)) return true;
    return Near(a, std::array<float, 4>{-b[0], -b[1], -b[2], -b[3]});
}

enum StateType : std::uint8_t { kBool = 0, kInt32 = 1, kDouble = 2, kString = 3 };

} // namespace SagaRuntimeApp::RuntimeNetSessionDetail
