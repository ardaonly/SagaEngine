// SPDX-License-Identifier: MPL-2.0
/// @file CSharpScriptHostNetCallbacks.cpp
/// @brief What scripts reach of a multiplayer game: who plays, who owns
///        what, and bytes to and from the server.
///
/// Without a net port the game is single player: the scripts are the
/// server of a game with no players, nothing is sent and no events come.
/// These calls need no capability. They change no object; handing a
/// character to a player only decides who moves it.

#include "CSharpScriptHostImpl.hpp"

#include <algorithm>
#include <cstring>
#include <limits>

namespace SagaEngine::Scripting
{

NativeCallbackStatus CSharpScriptHost::Impl::NetInfoFromManaged(
    const std::int64_t contextHandle, int* role, std::uint32_t* localPlayer)
{
    if (role == nullptr || localPlayer == nullptr) return NativeCallbackStatus::InvalidArgument;
    if (FindInstanceByContext(contextHandle) == nullptr) return NativeCallbackStatus::InvalidArgument;
    const auto* net = options.netPort;
    *role = static_cast<int>(net ? net->NetRole() : ScriptNetRole::Offline);
    *localPlayer = net ? net->LocalPlayerId() : 0;
    return NativeCallbackStatus::Ok;
}

NativeCallbackStatus CSharpScriptHost::Impl::NetPlayersFromManaged(
    const std::int64_t contextHandle, std::uint32_t* ids, const int capacity, int* count)
{
    if (count == nullptr || capacity < 0 || (capacity > 0 && ids == nullptr))
        return NativeCallbackStatus::InvalidArgument;
    *count = 0;
    if (FindInstanceByContext(contextHandle) == nullptr) return NativeCallbackStatus::InvalidArgument;
    if (options.netPort == nullptr) return NativeCallbackStatus::Ok;
    const auto players = options.netPort->PlayerIds();
    const auto written = std::min<std::size_t>(players.size(), static_cast<std::size_t>(capacity));
    std::copy_n(players.begin(), written, ids);
    *count = static_cast<int>(players.size());
    return NativeCallbackStatus::Ok;
}

NativeCallbackStatus CSharpScriptHost::Impl::NetPlayerNameFromManaged(
    const std::int64_t contextHandle, const std::uint32_t player, char* buffer, const int length)
{
    if (buffer == nullptr || length <= 0) return NativeCallbackStatus::InvalidArgument;
    buffer[0] = '\0';
    if (FindInstanceByContext(contextHandle) == nullptr) return NativeCallbackStatus::InvalidArgument;
    if (options.netPort == nullptr) return NativeCallbackStatus::OperationFailed;
    const auto name = options.netPort->PlayerName(player);
    if (name.empty()) return NativeCallbackStatus::OperationFailed;
    if (name.size() >= static_cast<std::size_t>(length)) return NativeCallbackStatus::InvalidArgument;
    std::memcpy(buffer, name.data(), name.size());
    buffer[name.size()] = '\0';
    return NativeCallbackStatus::Ok;
}

NativeCallbackStatus CSharpScriptHost::Impl::NetOwnerFromManaged(
    const std::int64_t contextHandle, const std::int64_t entityHandle, std::uint32_t* owner)
{
    if (owner == nullptr || entityHandle <= 0) return NativeCallbackStatus::InvalidArgument;
    *owner = 0;
    if (FindInstanceByContext(contextHandle) == nullptr) return NativeCallbackStatus::InvalidArgument;
    if (options.netPort != nullptr)
        *owner = options.netPort->OwnerOf(ScriptEntityHandle{static_cast<std::uint64_t>(entityHandle)});
    return NativeCallbackStatus::Ok;
}

NativeCallbackStatus CSharpScriptHost::Impl::NetSetOwnerFromManaged(
    const std::int64_t contextHandle, const std::int64_t entityHandle, const std::uint32_t player)
{
    if (entityHandle <= 0) return NativeCallbackStatus::InvalidArgument;
    if (FindInstanceByContext(contextHandle) == nullptr) return NativeCallbackStatus::InvalidArgument;
    if (options.netPort == nullptr) return NativeCallbackStatus::OperationFailed;
    return options.netPort->SetOwner(ScriptEntityHandle{static_cast<std::uint64_t>(entityHandle)}, player)
        ? NativeCallbackStatus::Ok : NativeCallbackStatus::OperationFailed;
}

NativeCallbackStatus CSharpScriptHost::Impl::NetSendFromManaged(const std::int64_t contextHandle,
    const std::uint32_t to, const int channel, const std::uint8_t* bytes, const int length,
    const int reliable)
{
    if (channel < 0 || channel > std::numeric_limits<std::uint16_t>::max() || length < 0 ||
        (length > 0 && bytes == nullptr))
        return NativeCallbackStatus::InvalidArgument;
    const auto* instance = FindInstanceByContext(contextHandle);
    if (instance == nullptr) return NativeCallbackStatus::InvalidArgument;
    if (options.netPort == nullptr) return NativeCallbackStatus::OperationFailed;
    // The calling behavior is named so the runtime can say what it costs.
    const ScriptNetSender sender{instance->selfEntity, instance->classId};
    return options.netPort->SendBytesFrom(sender, to, static_cast<std::uint16_t>(channel),
               {bytes, static_cast<std::size_t>(length)}, reliable != 0)
        ? NativeCallbackStatus::Ok : NativeCallbackStatus::OperationFailed;
}

NativeCallbackStatus CSharpScriptHost::Impl::NetNextEventFromManaged(
    const std::int64_t contextHandle, int* kind, std::uint32_t* player, int* channel, int* reliable,
    std::uint8_t* buffer, const int capacity, int* length)
{
    if (kind == nullptr || player == nullptr || channel == nullptr || reliable == nullptr ||
        length == nullptr || capacity < 0 || (capacity > 0 && buffer == nullptr))
        return NativeCallbackStatus::InvalidArgument;
    *kind = 0;
    *player = 0;
    *channel = 0;
    *reliable = 0;
    *length = 0;
    if (FindInstanceByContext(contextHandle) == nullptr) return NativeCallbackStatus::InvalidArgument;
    if (options.netPort == nullptr) return NativeCallbackStatus::Ok;
    // A message that does not fit stays for a call with a larger buffer.
    if (!pendingNetEvent)
    {
        ScriptNetEvent event;
        if (!options.netPort->NextEvent(event)) return NativeCallbackStatus::Ok;
        pendingNetEvent = std::move(event);
    }
    *length = static_cast<int>(pendingNetEvent->bytes.size());
    if (pendingNetEvent->bytes.size() > static_cast<std::size_t>(capacity))
        return NativeCallbackStatus::InvalidArgument;
    *kind = static_cast<int>(pendingNetEvent->kind);
    *player = pendingNetEvent->player;
    *channel = pendingNetEvent->channel;
    *reliable = pendingNetEvent->reliable ? 1 : 0;
    std::copy(pendingNetEvent->bytes.begin(), pendingNetEvent->bytes.end(), buffer);
    pendingNetEvent.reset();
    return NativeCallbackStatus::Ok;
}

NativeCallbackStatus CSharpScriptHost::Impl::NetRoundTripFromManaged(
    const std::int64_t contextHandle, const std::uint32_t player, float* milliseconds)
{
    if (milliseconds == nullptr) return NativeCallbackStatus::InvalidArgument;
    *milliseconds = 0.0F;
    if (FindInstanceByContext(contextHandle) == nullptr) return NativeCallbackStatus::InvalidArgument;
    if (options.netPort != nullptr) *milliseconds = options.netPort->RoundTripMs(player);
    return NativeCallbackStatus::Ok;
}

#define SAGA_NET_CALLBACK_BODY(expression)                                            \
    try                                                                               \
    {                                                                                 \
        auto* impl = LookupContext(contextHandle);                                    \
        return impl == nullptr                                                        \
            ? static_cast<int>(NativeCallbackStatus::InvalidArgument)                 \
            : static_cast<int>(expression);                                           \
    }                                                                                 \
    catch (...)                                                                       \
    {                                                                                 \
        return static_cast<int>(NativeCallbackStatus::OperationFailed);               \
    }

int CSharpScriptHost::Impl::NetInfoCallback(
    const std::int64_t contextHandle, int* role, std::uint32_t* localPlayer) noexcept
{
    SAGA_NET_CALLBACK_BODY(impl->NetInfoFromManaged(contextHandle, role, localPlayer))
}

int CSharpScriptHost::Impl::NetPlayersCallback(
    const std::int64_t contextHandle, std::uint32_t* ids, const int capacity, int* count) noexcept
{
    SAGA_NET_CALLBACK_BODY(impl->NetPlayersFromManaged(contextHandle, ids, capacity, count))
}

int CSharpScriptHost::Impl::NetPlayerNameCallback(const std::int64_t contextHandle,
    const std::uint32_t player, char* buffer, const int length) noexcept
{
    SAGA_NET_CALLBACK_BODY(impl->NetPlayerNameFromManaged(contextHandle, player, buffer, length))
}

int CSharpScriptHost::Impl::NetOwnerCallback(
    const std::int64_t contextHandle, const std::int64_t entity, std::uint32_t* owner) noexcept
{
    SAGA_NET_CALLBACK_BODY(impl->NetOwnerFromManaged(contextHandle, entity, owner))
}

int CSharpScriptHost::Impl::NetSetOwnerCallback(
    const std::int64_t contextHandle, const std::int64_t entity, const std::uint32_t player) noexcept
{
    SAGA_NET_CALLBACK_BODY(impl->NetSetOwnerFromManaged(contextHandle, entity, player))
}

int CSharpScriptHost::Impl::NetSendCallback(const std::int64_t contextHandle,
    const std::uint32_t to, const int channel, const std::uint8_t* bytes, const int length,
    const int reliable) noexcept
{
    SAGA_NET_CALLBACK_BODY(
        impl->NetSendFromManaged(contextHandle, to, channel, bytes, length, reliable))
}

int CSharpScriptHost::Impl::NetNextEventCallback(const std::int64_t contextHandle, int* kind,
    std::uint32_t* player, int* channel, int* reliable, std::uint8_t* buffer, const int capacity,
    int* length) noexcept
{
    SAGA_NET_CALLBACK_BODY(impl->NetNextEventFromManaged(
        contextHandle, kind, player, channel, reliable, buffer, capacity, length))
}

int CSharpScriptHost::Impl::NetRoundTripCallback(
    const std::int64_t contextHandle, const std::uint32_t player, float* milliseconds) noexcept
{
    SAGA_NET_CALLBACK_BODY(impl->NetRoundTripFromManaged(contextHandle, player, milliseconds))
}

#undef SAGA_NET_CALLBACK_BODY

} // namespace SagaEngine::Scripting
