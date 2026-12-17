// SPDX-License-Identifier: MPL-2.0
/// @file NetworkCost.cpp
/// @brief Reads the game's own network cost reports and says them for a person.

#include "SagaEditor/Play/NetworkCost.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <sstream>

namespace SagaEditor
{
namespace
{
std::string Text(const nlohmann::json& object, const char* key)
{
    const auto found = object.find(key);
    return found != object.end() && found->is_string() ? found->get<std::string>() : std::string{};
}

double Number(const nlohmann::json& object, const char* key)
{
    const auto found = object.find(key);
    if (found == object.end() || !found->is_number()) return 0.0;
    const double value = found->get<double>();
    return std::isfinite(value) && value > 0.0 ? value : 0.0;
}

std::uint32_t Count(const nlohmann::json& object, const char* key)
{
    const double value = Number(object, key);
    return value >= 4294967295.0 ? 4294967295U : static_cast<std::uint32_t>(value);
}

/// What carried the bytes, in the editor's words.
std::string WhatItIs(const NetworkCostLine& line)
{
    if (line.kind == "world")
    {
        if (line.detail == "removed") return "Removal";
        const std::string what = line.playerOwned ? "Character movement" : "Keeping it in step";
        return line.detail.empty() ? what : what + " (" + line.detail + ")";
    }
    if (line.kind == "shared") return "Shared value " + line.detail;
    if (line.kind == "rpc") return "RPC calls";
    if (line.kind == "sync") return "[Sync] values";
    if (line.kind == "message")
    {
        // The game writes "channel N" for a behavior's own low level channel.
        const std::string channel = line.detail.rfind("channel ", 0) == 0
            ? line.detail.substr(8) : line.detail;
        return channel.empty() ? "Own channel" : "Own channel " + channel;
    }
    if (line.kind == "players") return "Player list";
    if (line.kind == "owner") return "Who moves what";
    if (line.kind == "moves") return "Player's own movement";
    return line.kind;
}

std::string Recipients(const NetworkCostReport& report, const NetworkCostLine& line)
{
    if (report.role == "player") return "to the server";
    if (line.recipients <= 1) return "to 1 player";
    return "to " + std::to_string(line.recipients) + " players";
}

/// The two usual ways out, worded for what was sent.
std::vector<std::string> Suggestions(const NetworkCostLine& line)
{
    const std::string lowLevel =
        "Write this part with low level networking (ScriptNet.Send), so you choose "
        "exactly what goes out and to whom.";
    if (line.kind == "world")
        return {"Change it less often, or only when it matters to the game.",
                "If it only has to look right, move it on each player's screen with low "
                "level code and send just the start (ScriptNet.Send)."};
    if (line.kind == "shared")
        return {"Update this value less often, for example once a second for a timer.",
                lowLevel};
    if (line.kind == "sync")
        return {"Change this [Sync] value less often, or round it so tiny changes are not sent.",
                lowLevel};
    if (line.kind == "message")
        return {"Send less often: only when something changes, or a few times a second.",
                "Send it to the players who need it instead of everyone."};
    return {"Send less often: only when something changes, or a few times a second.",
            lowLevel};
}

void Judge(const NetworkCostReport& report, const NetworkCostLine& line, NetworkCostItem& item)
{
    // Bookkeeping the engine does for every game is shown, never flagged.
    if (line.kind == "players" || line.kind == "owner" || line.kind == "moves") return;
    const std::uint32_t everyone = std::max<std::uint32_t>(2, report.players);
    const bool toEveryone = report.role != "player" && line.recipients >= everyone;
    // The world goes out at most at the send rate, so "every frame" there
    // means close to that rate.
    const double everyFrame = line.kind == "world" && report.sendRateHz > 0
        ? std::min(kNetworkCostEveryFrameSends, 0.6 * report.sendRateHz)
        : kNetworkCostEveryFrameSends;
    const bool frequent = line.sendsPerSecond >= everyFrame;
    const bool heavy = line.bytesPerSecond >= kNetworkCostHeavyBytesPerSecond;
    // A character has to move for everyone; only its size can be a problem.
    const bool frameRateProblem = frequent && toEveryone && !line.playerOwned;
    if (!frameRateProblem && !heavy) return;

    item.expensive = true;
    const std::string who = item.name.empty() ? std::string("This") : item.name;
    const std::string rate = std::to_string(std::lround(line.sendsPerSecond));
    if (frameRateProblem)
        item.warning = who + " sends " + rate + " times a second to every player (" +
            FormatBytesPerSecond(line.bytesPerSecond) + ").";
    else
        item.warning = who + " sends " + FormatBytesPerSecond(line.bytesPerSecond) + " " +
            Recipients(report, line) + ".";
    item.suggestions = Suggestions(line);
}
} // namespace

std::optional<NetworkCostReport> ParseNetworkCostReport(std::string_view json)
{
    const auto document = nlohmann::json::parse(json, nullptr, false);
    if (document.is_discarded() || !document.is_object() ||
        Text(document, "format") != "saga.net-cost/1")
        return std::nullopt;
    NetworkCostReport report;
    report.role = Text(document, "role");
    report.playerName = Text(document, "playerName");
    report.players = Count(document, "players");
    report.sendRateHz = Count(document, "sendRateHz");
    report.wireBytesPerSecond = Number(document, "wireBytesPerSecond");
    const auto lines = document.find("lines");
    if (lines != document.end() && lines->is_array())
    {
        for (const auto& entry : *lines)
        {
            if (!entry.is_object()) continue;
            NetworkCostLine line;
            line.kind = Text(entry, "kind");
            line.entityId = Text(entry, "entity");
            line.name = Text(entry, "name");
            line.behavior = Text(entry, "behavior");
            line.detail = Text(entry, "detail");
            line.bytesPerSecond = Number(entry, "bytesPerSecond");
            line.sendsPerSecond = Number(entry, "sendsPerSecond");
            line.recipients = Count(entry, "recipients");
            const auto owned = entry.find("playerOwned");
            line.playerOwned = owned != entry.end() && owned->is_boolean() && owned->get<bool>();
            report.lines.push_back(std::move(line));
        }
    }
    return report;
}

std::optional<NetworkCostReport> ReadNetworkCostReport(const std::filesystem::path& path)
{
    std::ifstream in(path, std::ios::binary);
    if (!in) return std::nullopt;
    std::ostringstream text;
    text << in.rdbuf();
    return ParseNetworkCostReport(text.str());
}

NetworkCostView DescribeNetworkCost(const std::vector<NetworkCostReport>& reports)
{
    NetworkCostView view;
    for (const auto& report : reports)
    {
        view.measured = true;
        view.players = std::max(view.players, report.players);
        view.totalBytesPerSecond += report.wireBytesPerSecond;
        const std::string sender = report.role == "player"
            ? (report.playerName.empty() ? std::string("A player") : report.playerName)
            : std::string("Server");
        for (const auto& line : report.lines)
        {
            if (line.bytesPerSecond <= 0.0) continue;
            NetworkCostItem item;
            item.entityId = line.entityId;
            item.name = !line.name.empty() ? line.name : line.behavior;
            item.behavior = line.behavior;
            item.what = WhatItIs(line);
            item.sender = sender;
            item.bytesPerSecond = line.bytesPerSecond;
            item.sendsPerSecond = line.sendsPerSecond;
            item.recipients = line.recipients;
            item.summary = FormatBytesPerSecond(line.bytesPerSecond) + " " + Recipients(report, line);
            Judge(report, line, item);
            view.items.push_back(std::move(item));
        }
    }
    std::stable_sort(view.items.begin(), view.items.end(),
        [](const NetworkCostItem& a, const NetworkCostItem& b)
        {
            if (a.expensive != b.expensive) return a.expensive;
            return a.bytesPerSecond > b.bytesPerSecond;
        });
    for (const auto& item : view.items)
    {
        if (item.expensive) ++view.warnings;
        if (item.entityId.empty()) continue;
        auto& entity = view.byEntity[item.entityId];
        entity.bytesPerSecond += item.bytesPerSecond;
        if (item.expensive && !entity.expensive)
        {
            entity.expensive = true;
            entity.warning = item.warning;
        }
    }
    for (auto& [id, entity] : view.byEntity)
        entity.summary = FormatBytesPerSecond(entity.bytesPerSecond);
    return view;
}

NetworkCostView ReadNetworkCost(const std::vector<std::filesystem::path>& paths)
{
    std::vector<NetworkCostReport> reports;
    for (const auto& path : paths)
        if (auto report = ReadNetworkCostReport(path)) reports.push_back(std::move(*report));
    return DescribeNetworkCost(reports);
}

std::string FormatBytesPerSecond(double bytesPerSecond)
{
    char text[32];
    if (!std::isfinite(bytesPerSecond) || bytesPerSecond < 0.0) bytesPerSecond = 0.0;
    if (bytesPerSecond < 1024.0)
        std::snprintf(text, sizeof(text), "%.0f B/s", bytesPerSecond);
    else if (bytesPerSecond < 1024.0 * 1024.0)
        std::snprintf(text, sizeof(text), "%.1f KB/s", bytesPerSecond / 1024.0);
    else
        std::snprintf(text, sizeof(text), "%.1f MB/s", bytesPerSecond / (1024.0 * 1024.0));
    return text;
}

std::optional<NetworkCostVisibility> ParseNetworkCostVisibility(std::string_view text)
{
    if (text == "off") return NetworkCostVisibility::Off;
    if (text == "expensive") return NetworkCostVisibility::Expensive;
    if (text == "always") return NetworkCostVisibility::Always;
    return std::nullopt;
}

std::string_view NetworkCostVisibilityName(NetworkCostVisibility visibility) noexcept
{
    switch (visibility)
    {
        case NetworkCostVisibility::Off: return "off";
        case NetworkCostVisibility::Expensive: return "expensive";
        case NetworkCostVisibility::Always: return "always";
    }
    return "expensive";
}

} // namespace SagaEditor
