// SPDX-License-Identifier: MPL-2.0
/// @file RuntimeNetOptions.h
/// @brief How one SagaRuntime process takes part in a multiplayer game.

#pragma once

#include <cstdint>
#include <filesystem>
#include <string>

namespace SagaRuntimeApp
{

enum class RuntimeNetRole : std::uint8_t
{
    /// Single player. Every behavior runs; nothing goes over the network.
    Offline,
    /// The game's authority. Runs the rules, owns the score, sends the
    /// world to every player. Usually headless.
    Server,
    /// One player. Moves its own character, shows everything else as the
    /// server sends it.
    Client,
};

inline constexpr std::uint16_t kDefaultGamePort = 27015;

struct RuntimeNetOptions
{
    RuntimeNetRole role = RuntimeNetRole::Offline;
    /// Server: the UDP port to listen on. Client: the server's port.
    std::uint16_t port = kDefaultGamePort;
    /// Server: ask the home router to forward the port (UPnP) and show a
    /// join code. Off for editor play tests, on for an exported server.
    bool openRouterPort = false;
    /// Client: the server's IPv4 address or host name.
    std::string host = "127.0.0.1";
    /// Client: the name other players see.
    std::string playerName;
    /// Server: players beyond this are turned away.
    std::uint32_t maxPlayers = 8;
    /// Server: the fastest a player's own character may move, in metres per
    /// second. Faster reported moves are undone.
    float maxPlayerSpeed = 25.0F;
    /// How many times a second the world goes over the network.
    std::uint32_t sendRateHz = 30;
    /// Server: each player is sent only the objects within this many metres
    /// of a character they own, measured to the object's edge; the others
    /// are hidden on that player until they come near again. A player who
    /// owns no character is sent everything. 0 sends every object to every
    /// player.
    float interestRadius = 0.0F;
    /// Several players on one computer: each writes its result, startup
    /// record and log under its own name (result-v1.player-2.json) so they
    /// do not overwrite the server's. Empty uses the envelope's names.
    std::string outputTag;
    /// Optional local recording for this process only.
    std::filesystem::path recording;
    /// Measure what each object and behavior sends and write it, once a
    /// second, beside the result as net-cost.json (net-cost.<tag>.json for a
    /// player) for the editor to show. Off for a shipped game.
    bool measureCost = false;
};

} // namespace SagaRuntimeApp
