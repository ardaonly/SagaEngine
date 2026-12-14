// SPDX-License-Identifier: MPL-2.0
/// @file ZoneGameplaySession.h
/// @brief Interaction stream for one local zone connection.

#pragma once

#include "SagaEngine/Client/Gameplay/GameplayCommandClient.h"
#include "SagaEngine/Gameplay/GameplayBinding.h"
#include "SagaEngine/Networking/ServerPacketNormalizer.h"

#include <utility>

namespace SagaEngine::Client::Gameplay {

/// Create one instance per connection. Pass the binding from the server and target keys from the replica.
class ZoneGameplaySession final
{
public:
    using SendFrame = std::function<bool(const std::vector<uint8_t>&)>;

    explicit ZoneGameplaySession(SendFrame send)
        : commands_([send = std::move(send)](const SendContext&, const uint8_t* data, std::size_t size) {
            if (!send || size > Networking::kServerPacketFrameMaxBodyBytes) return false;
            std::vector<uint8_t> frame;
            frame.reserve(Networking::kServerPacketFrameHeaderSize + size);
            Cmd::ByteWriter writer(frame);
            writer.WriteU16(Networking::kServerPacketFrameMagic);
            writer.WriteU8(static_cast<uint8_t>(Networking::PacketType::AuthorityRequest));
            writer.WriteU8(0);
            writer.WriteU32(static_cast<uint32_t>(size));
            frame.insert(frame.end(), data, data + size);
            return send(frame);
        }) {}

    ZoneGameplaySession(const ZoneGameplaySession&) = delete;
    ZoneGameplaySession& operator=(const ZoneGameplaySession&) = delete;

    [[nodiscard]] bool ReceiveBinding(const Networking::Packet& packet)
    {
        const auto incoming = ::SagaEngine::Gameplay::GameplayBinding::Decode(packet);
        if (!incoming || incoming->revision <= binding_.revision) return false;
        binding_ = *incoming;
        sequence_ = 0;
        return true;
    }

    [[nodiscard]] ECS::EntityKey Actor() const noexcept { return binding_.actor; }

    [[nodiscard]] bool InteractWith(ECS::EntityKey target, Cmd::InteractKind kind = Cmd::InteractKind::Default,
                                    uint32_t contextId = 0, uint16_t optionIndex = 0)
    {
        if (!binding_.revision || target.id == ECS::INVALID_ENTITY_ID || sequence_ == UINT64_MAX ||
            kind > Cmd::InteractKind::PickUp) return false;
        Cmd::Interact command;
        command.kind = kind;
        command.targetEntity = target.id;
        command.targetGeneration = target.version;
        command.contextId = contextId;
        command.optionIndex = optionIndex;
        command.sessionRevision = binding_.revision;
        command.sequence = ++sequence_;
        return commands_.SendInteract(command);
    }

private:
    GameplayCommandClient commands_;
    ::SagaEngine::Gameplay::GameplayBinding binding_{};
    uint64_t sequence_{};
};

} // namespace SagaEngine::Client::Gameplay
