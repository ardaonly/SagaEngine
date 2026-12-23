// SPDX-License-Identifier: MPL-2.0
/// @file LocalSession.h
/// @brief A Play on this computer as the editor follows it: whether the game
///        (or a server and its player windows) runs, what happened to each
///        process and when, and what each object sends.
///
/// The editor learns this from the Play itself: the runtime process
/// controller says whether the game runs and how many player windows have
/// joined, and the game writes its network cost once a second
/// (NetworkCost.h). Nothing here is sample data.

#pragma once

#include "SagaEditor/Play/NetworkCost.h"

#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace SagaEditor
{

/// One Play as the editor sees it while it runs.
struct LocalPlaySession
{
    bool playing = false;
    std::string playSessionId;
    std::vector<std::filesystem::path> reports; ///< net-cost*.json of that Play.
    /// A server Play's local session: how many player windows it opens and
    /// how many have joined. 0 players is a single-player Play.
    bool starting = false;
    std::uint32_t players = 0;
    std::uint32_t playersJoined = 0;
};

/// One process of the session and how it stands: "Server" and "Running",
/// "Player 2" and "Joining". A single-player Play is one "Game".
struct LocalSessionProcess
{
    std::string name;
    std::string state;
    bool ready = false; ///< Running, or a player that has joined.
    bool server = false;
};

/// The processes of a Play that is starting or running; none otherwise.
[[nodiscard]] std::vector<LocalSessionProcess> LocalSessionProcesses(const LocalPlaySession& session);

/// Something that happened to a process, seconds after the Play started.
struct LocalSessionEvent
{
    double seconds = 0.0;
    std::string process; ///< "Server", "Player 1" or "Game".
    std::string event;   ///< "Starting", "Running", "Joined" or "Stopped".
    std::string value;   ///< "1 of 2" for a player that joined; often empty.
};

/// Keeps what happened during the last Play, from snapshots taken while it
/// runs. A new Play starts the list again; the list stays after it stops.
class LocalSessionLog
{
public:
    /// Compares `session` with the last one seen, `seconds` being any steady
    /// clock in seconds. True when an event was added.
    bool Observe(const LocalPlaySession& session, double seconds);
    [[nodiscard]] const std::vector<LocalSessionEvent>& Events() const noexcept { return events_; }
    [[nodiscard]] const std::string& PlaySessionId() const noexcept { return sessionId_; }

private:
    void Add(double seconds, std::string process, std::string event, std::string value = {});

    std::string sessionId_;
    double startedAt_ = 0.0;
    bool active_ = false;
    bool playing_ = false;
    std::uint32_t joined_ = 0;
    std::uint32_t players_ = 0;
    std::vector<LocalSessionEvent> events_;
};

/// "0:07" or "1:02:30", for the time column.
[[nodiscard]] std::string LocalSessionTime(double seconds);

/// What the network table shows: every sender, or only those of the
/// followed object when one is chosen. Most expensive first, as measured.
[[nodiscard]] std::vector<NetworkCostItem> LocalSessionNetworkRows(const NetworkCostView& cost,
                                                                   std::string_view followedEntityId);

} // namespace SagaEditor
