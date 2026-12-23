// SPDX-License-Identifier: MPL-2.0
/// @file RuntimeNetCost.cpp
/// @brief Counts what each part of a multiplayer game sends, a second at a time.

#include "RuntimeNetCost.h"

#include <algorithm>
#include <cstdio>
#include <fstream>
#include <limits>
#include <system_error>

namespace SagaRuntimeApp
{
namespace
{
constexpr std::uint32_t kWindowMs = 1000;
constexpr std::size_t kNoEntity = std::numeric_limits<std::size_t>::max();
/// The report keeps the most expensive sources; the rest is one line.
constexpr std::size_t kMaxLines = 200;

std::string FieldNames(std::uint8_t fields)
{
    if (fields & kCostFieldDestroyed) return "removed";
    if (fields & kCostFieldOutOfRange)
        return "out of range";
    std::string text;
    const auto add = [&](std::uint8_t bit, const char* name)
    {
        if (!(fields & bit)) return;
        if (!text.empty()) text += ", ";
        text += name;
    };
    add(kCostFieldPosition, "position");
    add(kCostFieldRotation, "rotation");
    add(kCostFieldScale, "scale");
    add(kCostFieldColor, "color");
    add(kCostFieldFlags, "visibility");
    return text;
}

void AppendJsonString(std::string& out, std::string_view text)
{
    out += '"';
    for (const char c : text)
    {
        switch (c)
        {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (static_cast<unsigned char>(c) < 0x20)
                {
                    char escaped[8];
                    std::snprintf(escaped, sizeof(escaped), "\\u%04x", static_cast<unsigned>(c));
                    out += escaped;
                }
                else
                {
                    out += c;
                }
        }
    }
    out += '"';
}

void AppendNumber(std::string& out, double value)
{
    char text[32];
    std::snprintf(text, sizeof(text), "%.1f", value);
    out += text;
}
} // namespace

std::string_view RuntimeNetCostKindName(RuntimeNetCostKind kind) noexcept
{
    switch (kind)
    {
        case RuntimeNetCostKind::World: return "world";
        case RuntimeNetCostKind::Shared: return "shared";
        case RuntimeNetCostKind::Rpc: return "rpc";
        case RuntimeNetCostKind::Sync: return "sync";
        case RuntimeNetCostKind::Message: return "message";
        case RuntimeNetCostKind::Players: return "players";
        case RuntimeNetCostKind::Owner: return "owner";
        case RuntimeNetCostKind::Moves: return "moves";
    }
    return "world";
}

RuntimeNetCostMeter::RuntimeNetCostMeter(std::filesystem::path reportPath, std::string role,
                                         std::uint32_t sendRateHz)
    : path_(std::move(reportPath)), role_(std::move(role)), sendRateHz_(sendRateHz)
{
    latest_.role = role_;
    latest_.sendRateHz = sendRateHz_;
}

void RuntimeNetCostMeter::Count(RuntimeNetCostKind kind, std::optional<std::size_t> entityIndex,
                                std::string_view behavior, std::string_view detail,
                                std::size_t bytes, std::uint32_t recipients,
                                std::uint8_t worldFields, std::uint64_t round)
{
    if (recipients == 0) return;
    Key key{kind, entityIndex.value_or(kNoEntity), std::string(behavior), std::string(detail)};
    auto [found, added] = window_.try_emplace(std::move(key));
    auto& tally = found->second;
    if (added && found->first.entity != kNoEntity && lookup_)
        std::tie(tally.entityId, tally.entityName) = lookup_(found->first.entity);
    tally.bytes += static_cast<std::uint64_t>(bytes) * recipients;
    tally.fields |= worldFields;
    if (round == 0)
    {
        ++tally.sends;
        tally.recipients = std::max(tally.recipients, recipients);
        return;
    }
    if (tally.lastRound != round)
    {
        ++tally.sends;
        tally.lastRound = round;
        tally.roundRecipients = 0;
    }
    tally.roundRecipients += recipients;
    tally.recipients = std::max(tally.recipients, tally.roundRecipients);
}

bool RuntimeNetCostMeter::Tick(std::uint32_t nowMs, std::uint32_t players,
                               std::uint64_t wireBytesSent)
{
    if (!windowStartMs_)
    {
        windowStartMs_ = nowMs;
        wireAtStart_ = wireBytesSent;
        return false;
    }
    const auto elapsed = nowMs - *windowStartMs_;
    if (elapsed < kWindowMs) return false;

    const double seconds = static_cast<double>(elapsed) / 1000.0;
    RuntimeNetCostReport report;
    report.role = role_;
    report.playerName = playerName_;
    report.players = players;
    report.sendRateHz = sendRateHz_;
    report.seconds = seconds;
    report.wireBytesPerSecond = wireBytesSent >= wireAtStart_
        ? static_cast<double>(wireBytesSent - wireAtStart_) / seconds : 0.0;
    for (const auto& [key, tally] : window_)
    {
        RuntimeNetCostLine line;
        line.kind = key.kind;
        line.entityId = tally.entityId;
        line.entityName = tally.entityName;
        line.behavior = key.behavior;
        line.detail = key.kind == RuntimeNetCostKind::World ? FieldNames(tally.fields) : key.detail;
        line.playerOwned = key.kind == RuntimeNetCostKind::World && key.detail == kNetCostPlayerOwned;
        line.bytesPerSecond = static_cast<double>(tally.bytes) / seconds;
        line.sendsPerSecond = static_cast<double>(tally.sends) / seconds;
        line.recipients = tally.recipients;
        report.partsBytesPerSecond += line.bytesPerSecond;
        report.lines.push_back(std::move(line));
    }
    std::stable_sort(report.lines.begin(), report.lines.end(),
        [](const RuntimeNetCostLine& a, const RuntimeNetCostLine& b)
        { return a.bytesPerSecond > b.bytesPerSecond; });
    if (report.lines.size() > kMaxLines)
    {
        RuntimeNetCostLine rest;
        rest.kind = RuntimeNetCostKind::World;
        rest.detail = "other objects";
        for (auto it = report.lines.begin() + kMaxLines; it != report.lines.end(); ++it)
        {
            rest.bytesPerSecond += it->bytesPerSecond;
            rest.sendsPerSecond += it->sendsPerSecond;
            rest.recipients = std::max(rest.recipients, it->recipients);
        }
        report.lines.resize(kMaxLines);
        report.lines.push_back(std::move(rest));
    }

    latest_ = std::move(report);
    window_.clear();
    windowStartMs_ = nowMs;
    wireAtStart_ = wireBytesSent;
    Write();
    return true;
}

std::string RuntimeNetCostMeter::ToJson(const RuntimeNetCostReport& report)
{
    std::string out;
    out.reserve(256 + report.lines.size() * 160);
    out += "{\"format\":\"saga.net-cost/1\",\"role\":";
    AppendJsonString(out, report.role);
    out += ",\"playerName\":";
    AppendJsonString(out, report.playerName);
    out += ",\"players\":" + std::to_string(report.players);
    out += ",\"sendRateHz\":" + std::to_string(report.sendRateHz);
    out += ",\"seconds\":";
    AppendNumber(out, report.seconds);
    out += ",\"wireBytesPerSecond\":";
    AppendNumber(out, report.wireBytesPerSecond);
    out += ",\"partsBytesPerSecond\":";
    AppendNumber(out, report.partsBytesPerSecond);
    out += ",\"lines\":[";
    bool first = true;
    for (const auto& line : report.lines)
    {
        if (!first) out += ',';
        first = false;
        out += "\n{\"kind\":";
        AppendJsonString(out, RuntimeNetCostKindName(line.kind));
        out += ",\"entity\":";
        AppendJsonString(out, line.entityId);
        out += ",\"name\":";
        AppendJsonString(out, line.entityName);
        out += ",\"behavior\":";
        AppendJsonString(out, line.behavior);
        out += ",\"detail\":";
        AppendJsonString(out, line.detail);
        out += ",\"bytesPerSecond\":";
        AppendNumber(out, line.bytesPerSecond);
        out += ",\"sendsPerSecond\":";
        AppendNumber(out, line.sendsPerSecond);
        out += ",\"recipients\":" + std::to_string(line.recipients);
        if (line.playerOwned) out += ",\"playerOwned\":true";
        out += '}';
    }
    out += "]}\n";
    return out;
}

std::filesystem::path RuntimeNetCostMeter::ReportPathFor(const std::filesystem::path& resultPath,
                                                         std::string_view outputTag)
{
    if (resultPath.empty()) return {};
    std::string name = "net-cost";
    if (!outputTag.empty())
    {
        name += '.';
        name += outputTag;
    }
    return resultPath.parent_path() / (name + ".json");
}

void RuntimeNetCostMeter::Write() const
{
    if (path_.empty()) return;
    // Write beside it, then swap, so the editor never reads half a report.
    auto temp = path_;
    temp += ".tmp";
    {
        std::ofstream file(temp, std::ios::binary | std::ios::trunc);
        if (!file) return;
        file << ToJson(latest_);
        if (!file) return;
    }
    std::error_code error;
    std::filesystem::rename(temp, path_, error);
    if (error)
    {
        // Windows refuses to replace a file another process has open; try again next second.
        std::filesystem::remove(temp, error);
    }
}

} // namespace SagaRuntimeApp
