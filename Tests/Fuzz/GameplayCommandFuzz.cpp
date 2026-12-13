// SPDX-License-Identifier: MPL-2.0
// Gameplay commands are the main thing players send to the server. The first
// byte picks which command decoder the rest of the input goes to.
#include "SagaEngine/Gameplay/Commands/CastSpell.h"
#include "SagaEngine/Gameplay/Commands/ChatMessage.h"
#include "SagaEngine/Gameplay/Commands/CommandCodec.h"
#include "SagaEngine/Gameplay/Commands/Equip.h"
#include "SagaEngine/Gameplay/Commands/Interact.h"
#include "SagaEngine/Gameplay/Commands/MoveRequest.h"
#include "SagaEngine/Gameplay/Commands/Trade.h"
#include "SagaEngine/Gameplay/Commands/UseItem.h"

#include <cstddef>
#include <cstdint>

using namespace SagaEngine::Gameplay::Commands;

namespace
{
template <typename Command>
void DecodeAs(const std::uint8_t* data, std::size_t size)
{
    ByteReader reader(data, size);
    Command command{};
    (void)Command::Decode(reader, command);
}
} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size)
{
    if (size == 0)
        return 0;
    const std::uint8_t* rest = data + 1;
    const std::size_t restSize = size - 1;
    switch (data[0] % 7)
    {
    case 0: DecodeAs<MoveRequest>(rest, restSize); break;
    case 1: DecodeAs<CastSpell>(rest, restSize); break;
    case 2: DecodeAs<Interact>(rest, restSize); break;
    case 3: DecodeAs<Trade>(rest, restSize); break;
    case 4: DecodeAs<UseItem>(rest, restSize); break;
    case 5: DecodeAs<Equip>(rest, restSize); break;
    default: DecodeAs<ChatMessage>(rest, restSize); break;
    }
    return 0;
}
