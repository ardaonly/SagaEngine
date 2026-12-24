// SPDX-License-Identifier: MPL-2.0
/// @file LocalSession.cpp
/// @brief Says how a Play on this computer stands and what happened to it.

#include "SagaEditor/Play/LocalSession.h"

#include "SagaEngine/Replay/MultiplayerRecording.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <limits>
#include <map>
#include <tuple>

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

std::string LocalSessionRecordingProcess(const std::filesystem::path& path)
{
    const std::string stem = path.stem().string();
    const std::string tag = ".player-";
    const auto at = stem.rfind(tag);
    return at == std::string::npos ? std::string("Server") : "Player " + stem.substr(at + tag.size());
}

namespace
{
std::string ValueText(const std::variant<bool, std::int32_t, double, std::string>& value)
{
    if (const auto* flag = std::get_if<bool>(&value)) return *flag ? "true" : "false";
    if (const auto* whole = std::get_if<std::int32_t>(&value)) return std::to_string(*whole);
    if (const auto* number = std::get_if<double>(&value))
    {
        char text[32];
        std::snprintf(text, sizeof text, "%g", *number);
        return text;
    }
    return std::get<std::string>(value);
}

void ReadOne(const std::filesystem::path& path, std::size_t order,
             std::vector<std::pair<std::size_t, LocalSessionTickEvent>>& events, LocalSessionRecordings& result)
{
    using SagaEngine::Replay::MultiplayerRecording;
    using SagaEngine::Replay::NetEventKind;
    using SagaEngine::Replay::WorldRecordResult;
    const std::string process = LocalSessionRecordingProcess(path);
    std::error_code error;
    if (!std::filesystem::is_regular_file(path, error))
    {
        result.problems.push_back(process + " saved no recording.");
        return;
    }
    MultiplayerRecording recording;
    if (recording.Load(path) != WorldRecordResult::Ok)
    {
        result.problems.push_back(process + "'s recording cannot be read.");
        return;
    }
    const bool server = process == "Server";
    const auto add = [&](std::uint32_t tick, std::string object, std::string event, std::string value)
    {
        events.push_back({order, {tick, process, std::move(object), std::move(event), std::move(value)}});
    };
    for (const auto& event : recording.Events(0, std::numeric_limits<std::uint32_t>::max()))
        switch (event.kind)
        {
            case NetEventKind::Joined: add(event.tick, "Game", "Player joined", "player " + std::to_string(event.peer)); break;
            case NetEventKind::Left: add(event.tick, "Game", "Player left", "player " + std::to_string(event.peer)); break;
            case NetEventKind::OwnerChanged:
                add(event.tick, "Object " + std::to_string(event.entity), "Owner changed",
                    event.peer ? "player " + std::to_string(event.peer) : std::string("server"));
                break;
            case NetEventKind::Disconnected: add(event.tick, "Game", "Disconnected", {}); break;
            default: break; // each message is counted on the Network tab
        }
    // Each checkpoint holds every value; show the first and each change.
    std::map<std::tuple<std::uint64_t, std::string, std::string>, std::string> seen;
    const auto& worlds = recording.Worlds();
    for (std::size_t frame = 0; frame < worlds.FrameCount(); ++frame)
    {
        const auto tick = worlds.TickAt(frame);
        const auto* checkpoint = tick ? recording.At(*tick) : nullptr;
        if (!checkpoint) continue;
        for (const auto& value : checkpoint->state)
        {
            const auto text = ValueText(value.value);
            const auto [last, first] = seen.try_emplace({value.entity, value.behavior, value.key}, text);
            if (!first && last->second == text) continue;
            last->second = text;
            add(*tick, value.behavior.empty() ? std::string("Game") : value.behavior,
                server ? "State published" : "State received", value.key + " = " + text);
        }
    }
}
} // namespace

LocalSessionRecordings ReadLocalSessionRecordings(const std::vector<std::filesystem::path>& paths)
{
    LocalSessionRecordings result;
    std::vector<std::pair<std::size_t, LocalSessionTickEvent>> events;
    for (std::size_t order = 0; order < paths.size(); ++order) ReadOne(paths[order], order, events, result);
    std::stable_sort(events.begin(), events.end(), [](const auto& a, const auto& b)
    { return std::tie(a.second.tick, a.first) < std::tie(b.second.tick, b.first); });
    result.cut = events.size() > kLocalSessionRecordedEventLimit;
    if (result.cut) events.resize(kLocalSessionRecordedEventLimit);
    result.events.reserve(events.size());
    for (auto& [order, event] : events) result.events.push_back(std::move(event));
    return result;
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
