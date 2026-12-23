// SPDX-License-Identifier: MPL-2.0
/// @file LocalSession.cpp
/// @brief Says how a Play on this computer stands and what happened to it.

#include "SagaEditor/Play/LocalSession.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace SagaEditor
{

std::vector<LocalSessionProcess> LocalSessionProcesses(const LocalPlaySession& session)
{
    std::vector<LocalSessionProcess> processes;
    if (!session.playing && !session.starting) return processes;
    const std::string state = session.playing ? "Running" : "Starting";
    if (session.players == 0)
    {
        processes.push_back({"Game", state, session.playing, false});
        return processes;
    }
    processes.push_back({"Server", state, session.playing, true});
    for (std::uint32_t player = 1; player <= session.players; ++player)
    {
        const bool joined = player <= session.playersJoined;
        processes.push_back({"Player " + std::to_string(player), joined ? "Connected" : "Joining", joined, false});
    }
    return processes;
}

void LocalSessionLog::Add(double seconds, std::string process, std::string event, std::string value)
{
    events_.push_back({std::max(0.0, seconds - startedAt_), std::move(process), std::move(event), std::move(value)});
}

bool LocalSessionLog::Observe(const LocalPlaySession& session, double seconds)
{
    const auto before = events_.size();
    const bool active = session.playing || session.starting;
    if (active && session.playSessionId != sessionId_)
    {
        // A new Play: what the last one did is no longer about this one.
        events_.clear();
        sessionId_ = session.playSessionId;
        startedAt_ = seconds;
        active_ = false;
        playing_ = false;
        joined_ = 0;
    }
    const std::string game = session.players > 0 || players_ > 0 ? "Server" : "Game";
    if (active && !active_)
    {
        players_ = session.players;
        Add(seconds, session.players > 0 ? "Server" : "Game", "Starting");
    }
    if (session.playing && !playing_)
        Add(seconds, session.players > 0 ? "Server" : "Game", "Running");
    if (session.players > 0 && session.playersJoined > joined_)
        for (std::uint32_t player = joined_ + 1; player <= session.playersJoined; ++player)
            Add(seconds, "Player " + std::to_string(player), "Joined",
                std::to_string(player) + " of " + std::to_string(session.players));
    if (!active && active_) Add(seconds, game, "Stopped");
    if (active) joined_ = std::max(joined_, session.playersJoined);
    if (!active) players_ = 0;
    active_ = active;
    playing_ = session.playing;
    return events_.size() != before;
}

std::string LocalSessionTime(double seconds)
{
    const auto whole = static_cast<long long>(std::floor(std::max(0.0, seconds)));
    char text[32];
    if (whole >= 3600)
        std::snprintf(text, sizeof text, "%lld:%02lld:%02lld", whole / 3600, whole / 60 % 60, whole % 60);
    else
        std::snprintf(text, sizeof text, "%lld:%02lld", whole / 60, whole % 60);
    return text;
}

std::vector<NetworkCostItem> LocalSessionNetworkRows(const NetworkCostView& cost, std::string_view followedEntityId)
{
    std::vector<NetworkCostItem> rows;
    for (const auto& item : cost.items)
        if (followedEntityId.empty() || item.entityId == followedEntityId) rows.push_back(item);
    return rows;
}

} // namespace SagaEditor
