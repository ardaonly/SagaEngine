// SPDX-License-Identifier: MPL-2.0
/// @file GameplayBinding.h
/// @brief Server-issued actor lifetime and interaction revision for one zone connection.

#pragma once

#include "SagaEngine/ECS/Entity.h"
#include "SagaEngine/Gameplay/Commands/CommandCodec.h"
#include "SagaEngine/Networking/Packet.h"

#include <array>
#include <optional>

namespace SagaEngine::Gameplay {

struct GameplayBinding
{
    ECS::EntityKey actor;
    uint64_t revision{};

    static constexpr uint16_t kVersion = 1;
    static constexpr std::size_t kSize = 2 + 4 + 2 + 8;

    [[nodiscard]] std::vector<uint8_t> Encode() const
    {
        if (!revision || actor.id == ECS::INVALID_ENTITY_ID) return {};
        std::vector<uint8_t> payload;
        payload.reserve(kSize);
        Commands::ByteWriter writer(payload);
        writer.WriteU16(kVersion);
        writer.WriteU32(actor.id);
        writer.WriteU16(actor.version);
        writer.WriteU64(revision);
        Networking::Packet packet(Networking::PacketType::AuthorityTransfer);
        if (!packet.WriteBytes(payload.data(), payload.size())) return {};
        return packet.GetSerializedData();
    }

    [[nodiscard]] static std::optional<GameplayBinding> Decode(const Networking::Packet& packet)
    {
        if (packet.GetType() != Networking::PacketType::AuthorityTransfer || packet.GetPayloadSize() != kSize)
            return std::nullopt;
        std::array<uint8_t, kSize> payload{};
        std::size_t offset = 0;
        if (!packet.ReadBytes(payload.data(), payload.size(), offset)) return std::nullopt;
        Commands::ByteReader reader(payload.data(), payload.size());
        if (reader.ReadU16() != kVersion) return std::nullopt;
        GameplayBinding binding{{reader.ReadU32(), reader.ReadU16()}, reader.ReadU64()};
        if (!reader.Ok() || !binding.revision || binding.actor.id == ECS::INVALID_ENTITY_ID)
            return std::nullopt;
        return binding;
    }
};

} // namespace SagaEngine::Gameplay
